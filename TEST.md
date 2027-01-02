# proven Test Matrix (v0.156.0)

This is the **catalog**: what every test checks, and where to start when one fails. Tests are plain C executables built and run by `nob.c`; no external framework is involved.

Labels such as `RFC-0007` or `B-043`, and bare file names such as `b024-find-last-benchmark.c`, refer to the maintainers' design records, backlog and measurement programs, which are not part of the published repository; every test and benchmark this file describes is.

For the **policy** - how tests are named, what each class is for, and the rules a new test has to satisfy - see [Naming](#naming) and [Change policy](#change-policy) (extended maintainer notes live outside the published tree).

## Naming

```text
tests/test_<class>_<subject>.c
```

The filename is the identifier. **There are no numbers.** Numbers were tried and they rotted: this catalog once ran `1..50` with `7a`, `30a`, `30b`, `30c`, `40a` wedged in wherever something new arrived, and five of its entries described files that had been deleted months earlier. The tests themselves were named `test_phase1` ... `test_phase22` - the development order, which is the one fact about a test that nobody ever needs.

The class says what kind of question the test answers:

| Class | Question | Count |
|---|---|---|
| `unit` | Does this module do what it says, used the way a caller uses it? | 191 |
| `contract` | Does it *refuse* what it says it refuses? | 14 |
| `regression` | Does a defect that actually shipped stay fixed? | 31 |
| `differential` | Does it agree with an oracle we did not write? | 5 |
| `portability` | Does it compile, link, and keep its platform branches intact where we cannot run it? | 17 |
| `stress` | Does it survive concurrency, under a sanitizer, long enough for a race to be likely? | 1 |
| `docs` | Are the claims the documentation makes still true? | 5 |
| `bench` | How fast is it? (Not a correctness gate.) | 5 |

## Table of contents

- [Running tests](#running-tests)
- [Log format](#log-format)
- [Test modes](#test-modes)
- [Unit tests](#unit-tests)
- [Contract and hardening tests](#contract-and-hardening-tests)
- [Regression tests](#regression-tests)
- [Differential tests](#differential-tests)
- [Portability tests](#portability-tests)
- [Stress tests](#stress-tests)
- [Documentation tests](#documentation-tests)
- [Benchmarks](#benchmarks)
- [Regression subset](#regression-subset)
- [Cross-build matrix](#cross-build-matrix)
- [Failure triage workflow](#failure-triage-workflow)
- [Change policy](#change-policy)
- [Release validation](#release-validation)

## Running tests

Compile the build driver first:

```sh
cc nob.c -o nob
```

Run the full hosted debug suite:

```sh
./nob build -build-root build-out/proven_c_lib
```

Run the warnings-as-errors gate:

```sh
./nob strict-error -build-root build-out/proven_c_lib
```

Run sanitizer modes:

```sh
./nob asan -build-root build-out/proven_c_lib
./nob ubsan -build-root build-out/proven_c_lib
./nob tsan -build-root build-out/proven_c_lib
```

A run stops at the first test that fails. To see every failure in one run, add `-keep-going`:
each test still runs once, in registry order, and the run ends with a
`[PROVEN][BUILD][KEEP_GOING][SUMMARY]` line and one `[PROVEN][BUILD][KEEP_GOING][FAILED]` line per
failing test, and exits 1. Test executables are linked in parallel, one per CPU, and run one at a
time.

```sh
./nob build -keep-going -build-root build-out/proven_c_lib
```

On a POSIX host, `-jobs N` runs up to N tests at once (and implies `-keep-going`). Each runs in a
directory of its own, `<build dir>/run/<test>/`, holding a symbolic link to every top-level entry
of the repository except `.git` and the build roots: a test reads `include/...` or `TEST.md` by
relative path as usual, and the fixture files it creates stay in its own directory. Each test's
output is captured and printed whole, in registry order. Stress and benchmark tests still run one
at a time afterwards, in the repository root. On Windows the flag is ignored with a note.

```sh
./nob asan -jobs 16 -build-root build-out/proven_c_lib
```

Run focused regression modes:

```sh
./nob regression -build-root build-out/proven_c_lib
./nob regression-asan -build-root build-out/proven_c_lib
./nob regression-ubsan -build-root build-out/proven_c_lib
```

Run the float parse path benchmark:

```sh
./nob bench-float -build-root build-out/proven_c_lib
```

Run freestanding checks:

```sh
./nob freestanding -build-root build-out/proven_c_lib
```

Run cross-build coverage:

```sh
./nob cross -build-root build-out/proven_c_lib
```

Every target ends as PASS, FAIL or SKIP, and the run prints one `[PROVEN][CROSS][RESULT]` line per target and a `[PROVEN][CROSS][SUMMARY]`. A missing compiler, or one that cannot build the target probe, is a SKIP - a verification gap, not a pass. The mandatory targets - `native-gcc-hosted`, `native-clang-hosted`, `windows-x86_64-winapi`, `windows-i686-winapi` - may not be skipped: if one is, the run fails. A real compile or link error fails the run, after every other target has still been tried.

Clean generated output:

```sh
./nob clean                                   # the default build root, build/
./nob clean -build-root build-out/proven_c_lib
```

`clean` removes the selected build root without following symlinks. It refuses `.`, `/` and any path with `..`, and removes a root other than `build` only when it carries the `.proven-build-root` marker that nob writes into every build root it creates.

Rebuilds are header-precise: every object and test executable is built with a compiler dependency file (`-MMD`), and its cache key is the exact command plus the contents of every file that dependency file names. `build_headers.inc` remains the list of headers the build validates, not what triggers a rebuild.

## Log format

`nob.c` prints structured metadata before every hosted or freestanding test executable is linked and run. `./nob cross` uses the same shape for each available cross target, with `path=cross/<target-name>`. The build driver also prints build-level begin, environment, phase, source, test, summary, fail, and pass lines so platform setup problems on Windows/MSYS2 are visible instead of looking like a silent no-op.

Standard build-driver lines:

```text
[PROVEN][BUILD][BEGIN] mode=<mode> cc=<compiler> ld=<linker> build_root=<root> build_dir=<mode output directory>
[PROVEN][BUILD][ENV] runtime=<runtime label> platform=<posix-or-windows>
[PROVEN][BUILD][PHASE] library compilation start source_count=<n>
[PROVEN][BUILD][SOURCE][REBUILD] path=<source file>
[PROVEN][BUILD][SOURCE][CACHED] path=<source file>
[PROVEN][BUILD][PHASE] test link-and-run start test_count=<n>
[PROVEN][BUILD][TEST][REBUILD] path=<test executable>
[PROVEN][BUILD][TEST][CACHED] path=<test executable>
[PROVEN][BUILD][TEST][RUN] path=<test executable>
[PROVEN][BUILD][SUMMARY] mode=<mode> rebuilt_sources=<n> cached_sources=<n> rebuilt_tests=<n> cached_tests=<n>
[PROVEN][BUILD][NOTE] <Windows/MSYS2 note when applicable>
[PROVEN][BUILD][PASS] mode=<mode> build_dir=<mode output directory>
```

Standard build-run lines:

```text
[PROVEN][TEST][BEGIN] path=<test executable path> title=<short title>
[PROVEN][TEST][INTENT] <what this executable validates>
[PROVEN][TEST][FAIL_HINT] <where to start if this executable fails>
[PROVEN][TEST][PASS] path=<test executable path>
```

Standard failure lines:

```text
[PROVEN][TEST][FAIL] path=<test executable path> stage=<link|install|run>
[PROVEN][TEST][FAIL_HINT] <stage-specific or test-specific debugging hint>
```

Standard assertion lines printed by `tests/proven_test.h`:

```text
[PROVEN][CHECK][FAIL] file=<source file> line=<line>
[PROVEN][CHECK][COND] <failed C condition>
[PROVEN][CHECK][INTENT] <why this check exists>
[PROVEN][CHECK][FAIL_HINT] <what to inspect first>
```

Standard informational and pass lines printed by test executables:

```text
[PROVEN][TEST][INFO] <message>
[PROVEN][TEST][PASS] <message>
[PROVEN][SECTION][BEGIN] name=<sub-test name>
[PROVEN][SECTION][INTENT] <sub-test intent>
[PROVEN][SECTION][FAIL_HINT] <sub-test failure hint>
```

The older test files still use many direct `PROVEN_TEST_INFO` calls. Those messages now share the `[PROVEN][TEST][INFO]` prefix. New or substantially edited tests should prefer `PROVEN_TEST_SECTION(name, intent, hint)` for each logically separate sub-check group.

The float parse path benchmark uses the same test harness and emits its timing rows through `[PROVEN][TEST][INFO]` so the captured output can be saved directly as a dated markdown report. Those reports live in a maintainers' record, not in the published repository, so a reader of this repository will not find them here.

## Test modes

### `build`

Intent: compile the hosted library in debug mode and run the complete hosted runtime suite.

What it checks:

- All hosted source files compile together with the public headers.
- All hosted test executables link against the same object set.
- The full set of runtime behavior checks succeeds without sanitizer instrumentation.

Failure tip: start from the first `[PROVEN][TEST][FAIL]` line. If the stage is `link`, inspect the immediately preceding compiler or linker diagnostic. If the stage is `run`, inspect the test-specific failure hint and the failing assertion.

### `release`

Intent: compile the hosted library with optimization and `NDEBUG` (`-O3 -DNDEBUG`) and run the complete hosted runtime suite.

What it checks:

- Optimized builds do not rely on debug-only initialization or timing.
- Undefined behavior that is hidden in debug mode is less likely to survive optimization.
- Public headers and implementation still agree under `-O3`.
- The library's misuse validation (pool double-free scan, map key overlap check) is compiled out, as a release build intends; the contract tests for it skip their trap assertions. It was compiled in until B-036 and made pool teardown quadratic: 20,000 frees took 59.6 ms against 0.05 ms (`b036-pool-teardown-benchmark.c`).

### `hardened`

Intent: the optimized build with the misuse validation kept in (`-O2 -DNDEBUG -DPROVEN_HARDENED=1`), running the complete hosted suite.

What it checks:

- The validation that `release` compiles out still works under optimization: the pool and map contract tests exercise their trap paths here.
- Every build logs `[PROVEN][BUILD][PROFILE]` saying which validation it contains, so a log is never read as more than it was.

Failure tip: compare with `./nob build`. A failure only in release mode often means undefined behavior, invalid aliasing, stale borrowed views after reallocation, or missing initialization.

### `strict`

Intent: run the hosted suite with extra compiler warnings enabled.

What it checks:

- The code remains warning-clean under the compiler's normal warning policy.
- Suspicious conversions, unused variables, and portability risks are visible before release.

Failure tip: warnings are not fatal in this mode, but they should still be treated as defects. Use the warning location and then rerun `strict-error` after fixing it.

### `strict-error`

Intent: make warnings fatal and run the hosted suite.

What it checks:

- The codebase is warning-clean enough to be used as a dependency in strict C projects.
- Header changes do not introduce warnings into tests that include the public API.

Failure tip: fix the first compiler warning as a source issue, not by suppressing it globally. If a warning is target-specific, isolate it behind the relevant PAL or feature guard.

### `asan`

Intent: run the hosted suite under AddressSanitizer.

What it checks:

- Heap use-after-free, double free, buffer overflow, stack overflow, and some leak paths.
- Allocator trait routing for heap, arena, pool, arrays, maps, and growable strings.

Failure tip: read the ASan stack trace first. For growable containers, suspect stale views or stale element pointers after reallocation. For arenas, suspect capacity arithmetic or alignment rounding.

### `ubsan`

Intent: run the hosted suite under UndefinedBehaviorSanitizer.

What it checks:

- Signed integer overflow, invalid shifts, misaligned access, invalid casts in instrumented code, and other UB classes supported by the compiler.
- C23 checked arithmetic wrappers are not bypassed in overflow-prone paths.
- A report stops the program (`-fno-sanitize-recover=undefined`, since v0.112.1), so it fails the test that ran it; before, UBSan only printed and the run passed.
- Run it with clang too - `./nob ubsan -cc clang -build-root build/clang-ubsan`, as the release script does: gcc's UBSan does not report an offset applied to a null pointer (`{NULL, 0} + 0`), clang's does.

Failure tip: the failing expression is usually the bug. Do not paper over it with casts unless the conversion is explicitly proven and guarded.

### `tsan`

Intent: run the hosted suite under ThreadSanitizer.

What it checks:

- Data races in the job system and any hosted code that uses atomics or worker threads.
- Worker startup, queue submission, shutdown, and exactly-once job execution under instrumentation.

Failure tip: if TSAN reports a race, inspect `src/proven/job.c` and `platform/proven_sys_thread.c` first. Make the memory ordering and ownership contract explicit before changing code.

### `regression`, `regression-asan`, `regression-ubsan`

Intent: run only focused historical regressions, optionally with sanitizers.

What it checks:

- Previously fixed bugs stay fixed.
- Source-contract checks remain synchronized with portability expectations.
- Bug-fix verification is faster than a complete suite run.

Failure tip: do not delete a regression because it feels narrow. It exists because the same class of bug already happened. Read the corresponding section below and preserve the contract.

### `bench-float`

Intent: run the three benchmark executables - the float parse path benchmark, the mixed-corpus float parse benchmark, and the primitive throughput benchmark - and write a dated report. Despite the name, this mode is not float-only. The reports live in a maintainers' record, not in the published repository.

What it checks:

- Each path-specific corpus still matches host `strtod` before any timing starts.
- The shared ASCII parser, the `proven_strtod()` wrapper, and host `strtod` can be timed on the same path-oriented corpora.
- The benchmark output stays suitable for archival in a dated docs file.

Failure tip: if a path corpus fails, inspect `float/src/float_parse.c` and `float/src/decimal_input.c` first. If the timing rows look implausible, check the compiler mode, the corpus split, and any host-specific CPU throttling before changing the parser.

### `freestanding`

Intent: compile and run the reduced `PROVEN_FREESTANDING` configuration.

What it checks:

- Hosted-only modules are excluded.
- `PROVEN_FMT_NO_FLOAT` and `PROVEN_NO_U16STR` builds still work.
- Core allocator-backed containers, formatting without floats, scanning, and algorithms work without OS-backed services.

The separate GCC/ELF check `scan-no-float/run.sh` tests the default input path with
floating output disabled and links `PROVEN_SCAN_NO_FLOAT` without the decimal object.
It checks cursor state and partial writes, then inspects an integer-only formatted
scan linked with section garbage collection, with and without LTO.

Failure tip: any dependency on filesystem, mmap, sysio, environment, time, threads, or hosted heap is suspicious in this mode. Keep the freestanding subset small and explicit.

### `cross`

Intent: compile the library and smoke tests for every available target compiler.

What it checks:

- Public headers are portable across hosted Linux, Windows MinGW, and freestanding embedded targets that exist on the build server.
- Every target is reported PASS, FAIL or SKIP; a skipped mandatory target (native gcc/clang, both Windows word sizes) or any real failure fails the run.
- The other optimisation levels (v0.77.1): `native-gcc-hosted-O1`, `native-gcc-hosted-Os`, `native-clang-hosted-O2` and `linux-i686-multilib-hosted-O1` compile everything again with `-Werror` at that level. Every other mode compiles at `-O0` or `-O3`, where code under `__OPTIMIZE__` behaves differently or is not seen at all; v0.77.0's `optimize` pragma broke `-O1` and `-Os` and nothing here noticed.

Failure tip: identify the target name in the log, then check whether the failure is from compiler availability, sysroot usability, or actual source incompatibility. Cross compilation does not replace runtime testing on the target.

### The full suite on Windows

The whole hosted suite also runs natively on Windows, cross-built with mingw-w64:

```sh
./nob build -no-run -cc x86_64-w64-mingw32-gcc -build-root build/win    # or i686-w64-mingw32-gcc
```

`-no-run` builds and installs every test executable and runs none. The build driver asks the compiler for its target (`-dumpmachine`); for a Windows target the executables are `.exe`, linked `-static` with `-lbcrypt`, and never `-ldl`. A maintainers' script (`win11kd-full-suite.sh`, not in this repository) builds both word sizes, sends the tracked tree and the executables to a Windows machine, and runs them there with `win11kd-run-suite.ps1`, which records PASS, FAIL, SKIP (a POSIX-only test that skipped itself - counted apart, since it proves nothing on Windows) and TIMEOUT per test.

v0.156.0, 2027-01-03: the full suite on the release's code (after it only this line changed) - 537 targets on each word size, tests and manual examples: x86-64 526 PASS, i686 526 PASS, none failed, every exit code read; 11 on each are for other systems and say SKIP.

v0.155.0, 2027-01-02: the full suite on the release's code (after it only this line changed) - 537 targets on each word size, tests and manual examples: x86-64 526 PASS, i686 526 PASS, none failed, every exit code read; 11 on each are for other systems and say SKIP.

v0.154.1, 2027-01-01: the full suite on the release's code (after it only this line changed) - 537 targets on each word size, tests and manual examples: x86-64 526 PASS, i686 526 PASS, none failed, every exit code read; 11 on each are for other systems and say SKIP.

v0.154.0, 2026-12-29: the full suite on the release's code (after it only this line changed) - 537 targets on each word size, tests and manual examples: x86-64 525 PASS, i686 526 PASS, none failed; 11 on each are for other systems and say SKIP. For one x86-64 test (`test_unit_memory_views`) the runner read no exit code; its output said it passed, and it exited 0 in five runs by hand.

v0.153.0, 2026-12-29: the full suite on the release's code (after it only this line and maintainers' notes changed) - 534 targets on each word size, tests and manual examples: x86-64 523 PASS, i686 523 PASS, none failed; 11 on each are for other systems and say SKIP.

v0.152.1, 2026-12-28: the full suite on the release's code (after it only this line changed) - 525 targets on each word size, tests and manual examples: x86-64 514 PASS, i686 514 PASS, none failed; 11 on each are for other systems and say SKIP.

v0.152.0, 2026-12-27: the full suite on the release's code (after it only this line changed) - 525 targets on each word size, tests and manual examples: x86-64 514 PASS, i686 514 PASS, none failed; 11 on each are for other systems and say SKIP.

v0.151.1, 2026-12-27: the full suite on the release's code (c805d8bc; after it only the version and documents changed) - 524 targets on each word size, tests and manual examples: x86-64 513 PASS, i686 513 PASS, none failed; 11 on each are for other systems and say SKIP.

v0.151.0, 2026-12-26: the full suite on b79b1682 - 524 targets on each word size, tests and manual examples: x86-64 513 PASS, 0 FAIL, 11 SKIP; i686 512 PASS, 1 FAIL, 11 SKIP. The failure was `test_unit_http_server`, whose graceful end left 54 ms of its 600 for Windows; with the test corrected (ca609e88) it passes on both word sizes. The library's code is that of the release. The 11 are for other systems.

v0.150.0, 2026-12-25: the full suite on the release's code (fcbd6908; after it only the version and documents changed) - 520 targets on each word size, tests and manual examples: x86-64 509 PASS, i686 509 PASS, none failed; 11 on each are for other systems and say SKIP.

v0.149.0, 2026-12-24: the full suite on the release's code (b20e00d4; after it only the version and documents changed) - 515 targets on each word size, tests and manual examples: x86-64 504 PASS, i686 504 PASS, none failed; 11 on each are for other systems and say SKIP.

v0.148.0, 2026-12-24: the full suite on the release's code (9fb6c13a; after it only the version, documents and one test's string initializer changed) - 514 targets on each word size, tests and manual examples: x86-64 503 PASS, i686 503 PASS, none failed; 11 on each are for other systems and say SKIP. `tests/test_unit_memory_views` on x86-64 ended the first time without an exit code to read, and passed three times when run again.

v0.147.0, 2026-12-21: partial run on the release's code (57464a65, its last commit before the version commit; no platform-layer changes, DECISIONS D-64) - x86-64 and i686 cross-builds (512 targets each, system DLLs only) and native Windows execution of `tests/test_unit_aead_stream` and `en/ex_13_aead_stream` all PASS on both word sizes (4/4).

v0.146.0, 2026-12-21: the full suite on the release's code (69e5cf82, its last commit before the version commit) - x86-64 497 PASS, 0 FAIL, 11 SKIP, 0 timeout, 1 NOCODE (`tests/test_unit_memory_views`, whose stdout ended with `[PROVEN][TEST][PASS] All Phase 1 Tests Passed Successfully!` and empty stderr); i686 498 PASS, 0 FAIL, 11 SKIP, 0 timeout, 0 nocode; `test_unit_fs_watch`, `en/ex_05_fs_watch`, `ko/ex_05_fs_watch`, `en/ex_15_fs_watch`, `ko/ex_15_fs_watch`, `test_unit_loop_ops`, `test_unit_fs_ops`, `test_contract_protected_destination` and `test_regression_fs_refusal_codes` all PASS on both word sizes.

v0.145.0, 2026-12-21: the full suite on the release's code (0c733fb1, its last commit before the version commit) - x86-64 493 PASS, 0 FAIL, 11 SKIP (no timeout, no nocode); i686 492 PASS, 1 FAIL, 11 SKIP on the initial pass (`en/ex_06_proc` hit its 5 s read deadline under VM load while `ko/ex_06_proc` and `test_unit_proc` passed; `en/ex_06_proc` passed 5/5 on rerun); `test_unit_time_calendar`, `test_unit_algorithm`, `test_unit_http_body`, `test_unit_http_client`, `test_unit_http_client_h3`, `test_unit_http_server`, `test_unit_http_event`, `test_unit_http_event_h2`, `test_unit_http_event_h3` and the updated examples among them.

v0.144.0, 2026-12-20: the full suite on the release's code (219c8d30, its last commit before the version commit) - PASS: x86-64 493 PASS and i686 493 PASS, 0 FAIL, 11 SKIP each, no timeout and none without an exit code; `test_unit_spsc`, `test_unit_net_udp_opts`, `test_unit_net_interfaces`, `test_unit_array`, `test_unit_float_math`, `test_unit_http_client`, `test_unit_net_tcp` and the `ex_09_net_udp_opts` and `ex_09_net_interfaces` examples among them.

v0.143.0, 2026-12-19: the full suite on the release's code (5d56544c, its last commit before the version commit) - PASS: x86-64 484 PASS and i686 484 PASS, 0 FAIL, 11 SKIP each, no timeout and none without an exit code; `test_unit_proc`, `test_unit_pkcs12` and the `ex_06_proc` and `ex_13_pkcs12` examples among them.

v0.142.0, 2026-12-18: the full suite on the release's code (its last commit before the version commit, which changes version strings only) - PASS: x86-64 478 PASS and i686 478 PASS, 0 FAIL, 11 SKIP each, no timeout and none without an exit code; `test_unit_fs_trash`, `test_unit_fs_ops` and `test_unit_fs_faults` among them. The runs of RFC-0078 phase 5 before it follow.

RFC-0078 phase 5 (D-106), 2026-12-18: the full suite on its first commit - FAIL: x86-64 476 PASS, 1 FAIL, 1 TIMEOUT, 11 SKIP; i686 the same. `test_unit_fs_ops` failed on a link's text (the test expected `/`; Windows stores `\`, as `proven_fs_symlink` says) and, past it, on a receipt joined with `\` (fixed: the caller's spelling is kept); `test_unit_fs_trash` hung in a shell run holding a folder and an item inside it (fixed: such items go in separate runs). Then `test_unit_fs_ops`, `test_unit_fs_trash` and `test_unit_fs_faults` alone (a partial run, D-64) on the fixed code: PASS on both, the deepest long path going through the staging rename. A manual check with the Recycle Bin of C: turned off for the user: `proven_fs_trash`, `proven_fs_trash_each` and a path whose 8.3 form is past `MAX_PATH` (staged, refused, renamed back) all `PROVEN_ERR_UNSUPPORTED` with the files kept, on both; the setting put back.

v0.141.0's code, run after its release on 2026-12-18: FAIL - x86-64 475 PASS, 1 FAIL, 11 SKIP and one without an exit code (`test_unit_memory_views` again, which printed its PASS); i686 476 PASS, 1 FAIL, 11 SKIP. The failure, on both, was `test_unit_fs_ops`, the first Windows run of the `fs_ops` code: `proven_fs_copy_file` of a directory was `PROVEN_ERR_PERMISSION` rather than `PROVEN_ERR_INVALID_STATE` (fixed since), and the test stops at its first failed check, so the rest of it - tree copies, moves, the swap, the scoped forms - did not run on Windows then. `test_unit_fs_trash` (the Recycle Bin) and `test_unit_blake2b_argon2` passed. Before that run, for v0.141.0's release: NOT RUN - the Windows machine was unreachable. v0.140.0, 2026-12-17: NOT RUN - the Windows machine was still unreachable. The two Windows changes of this release, `proven_fs_copy_file` through `CopyFileExW` and `proven_fs_trash` through `IFileOperation`, have not run on Windows; they are cross-built with mingw-w64 (x86-64 and i686) only. v0.139.0, 2026-12-17: NOT RUN - the Windows machine was unreachable. The Windows paths of the `fs_ops.h` calls (`ReplaceFileW`, the Recycle Bin through `SHFileOperationW`, removing a junction) have not run on Windows, nor have the new BLAKE2s and XChaCha20-Poly1305 (portable code). v0.138.0, 2026-12-16: the full run below found three failures, fixed before the release; then, partial (the fix in `fs_scope.c`), the 57 tests and manual examples whose path names fs, ex_05 or memory_views, x86-64 52 PASS and i686 52 PASS, 0 FAIL, 5 SKIP each. v0.137.1, 2026-12-15: documentation only (manual TOC layout and numerical chapter order), no Windows run. v0.134.0, 2026-12-09, partial (NFC and NFD; portable code, no platform change): the 15 tests and manual examples whose path names unicode or ex_03, x86-64 15 PASS and i686 15 PASS, 0 FAIL (run again on the final commit, the same). v0.133.1, 2026-12-09: documentation only (the README's opening), no Windows run. v0.133.0, 2026-12-09, partial again (the TLS exporter): the same 49, x86-64 48 PASS and 1 FAIL - `test_unit_http_event`, an idle TLS connection quiet for a second held 1,184 bytes against a bound of 1,152, the exporter's 48 bytes; the bound raised to 1,216 - then the 20 whose path names the event server, x86-64 20 PASS and i686 20 PASS; i686 49 PASS on the first run. v0.132.1, 2026-12-09, again partial (the TLS 1.3 client only), x86-64 49 PASS and i686 49 PASS, 0 FAIL. v0.132.0, 2026-12-08, a partial run (as D-64 for v0.131.0: the release changed TLS and certificate code only, not the platform layer): the 49 tests and manual examples whose path names TLS, QUIC, HTTP/3, certificates, random or the event server, `test_unit_tls_adversary` among them, x86-64 49 PASS and i686 49 PASS, 0 FAIL. The last full run follows.

Last full run, 2026-12-16, Windows 11 test VM (v0.138.0's version commit, before the `fs_scope` fix): x86-64 467 PASS, 3 FAIL, 11 SKIP and one without an exit code (`test_unit_memory_views`, which passed when run again); i686 468 PASS, 3 FAIL, 11 SKIP. The three failures, the same on both, were `test_unit_fs_scope` and `ex_05_fs_scope` (en/ko): `NO_CROSS_MOUNT` compared a leaf's stat volume (the 32-bit serial on Windows) with the root's object identity (the 64-bit one), so `proven_fs_scope_stat` and `proven_fs_scope_remove` refused every leaf; fixed and run again (above). The run before, 2026-12-14 (v0.137.0's code): x86-64 456 PASS, 0 FAIL, 11 SKIP; i686 the same. The eleven skips are fixtures whose subject is POSIX: `test_portability_nob_std_probe` and `test_portability_nob_clean` (they drive `./nob` through a POSIX shell), `test_portability_compile_nonet`, `test_portability_compile_nobrotli` and `test_portability_compile_nohttp3` (they drive the host compiler through one), `test_regression_fs_walk_errors` (libc interposition with `dlsym`), `test_unit_fs_walk` (chmod 000 and `ln -s` cycles), `test_regression_fs_backslash_parent` (a backslash as an ordinary byte), `test_regression_fs_private_staging` and `test_regression_fs_perms_and_types` (POSIX modes), and `test_regression_http3_port` (it supplies `bind`, on Linux). `test_unit_sysio_streams`, `test_regression_scanner_float_split` and `test_regression_scanner_short_read` run on Windows too.

## Test catalog


The hosted full run builds and executes 256 registered tests - 256 executables in all. The manual's 270 example programs and the documentation checks that read its sources are run by the maintainers' build before each release; the examples ship with the manual's web edition, a release asset. `./nob regression` re-runs a 37-test subset, `./nob freestanding` a 5-test subset, and `./nob bench-float` 5 benchmarks. The tree holds 269 test files: the 255 above, the 5 freestanding-only and 5 benchmark entries, and 3 cross-only sources that only `./nob cross` builds (two smoke programs and the no-CRT link).

These counts come from the same preprocessed registry manifest compiled by `nob.c` and
`tests/test_docs_test_catalog`. The gate also fails when a registry contains duplicates, a
regression is absent from the hosted suite, a test source belongs to no hosted, freestanding,
benchmark, or cross-only registry, or a registered test has no entry in this file. It exists
because both sides had already stopped being true: this catalog claimed 118 tests when the real
number was different, and ten registered tests were missing from it entirely.

Tests are named `test_<class>_<subject>`, and the name is the identifier - there are no numbers.
Numbers rot: this catalog used to run 1..50 with `7a`, `30a`, `30b`, `30c`, `40a` wedged in wherever something new arrived, and five of its entries described files that had been deleted months earlier.

The class says what kind of question the test answers:

- **`unit`** - One module's public API, used the way a caller uses it. These are the tests that say what the library *does*.
- **`contract`** - The public invariants: misuse, corrupted structs, exhausted allocators, refused input. These say what the library *refuses to do*, which is the half a caller cannot infer from the happy path.
- **`regression`** - One test per defect that actually shipped. Each is named for what broke, not for a version or a number, and each was verified to FAIL against the pre-fix source. A regression test that passes before the fix is not a regression test.
- **`differential`** - Correctness against an independent oracle - the host libc, or a corpus with known-good answers. These catch what a self-written expectation cannot: a wrong belief held consistently by both the code and its test.
- **`portability`** - Freestanding builds, cross-target builds, source-level platform contracts, and the build driver's own standard probe. Most of these cannot be *run* on the host, so they check what can be checked: that the code compiles, links where configured, and keeps its platform branches intact.
- **`stress`** - Concurrency under a sanitizer, over enough iterations to make a race likely rather than theoretical.
- **`docs`** - The documentation is checked by the build, not by eye: every public function has an alias and is named in the manual, the manual never documents a function that does not exist, every example the manual prints is a program that compiles and runs, no example drifts from its chapter, and the version string agrees with itself everywhere, every module section carries its intent/reference/structures/example/counter-example, and every factual claim the chapters make is true. These are the **gates** in `DOCUMENTING.md` Section 2 - each one exists because the thing it forbids already happened.
- **`bench`** - Timing, not correctness. A benchmark regression is a signal to investigate; a checksum drift inside one is a correctness failure and does fail the build.

## Unit tests

One module's public API, used the way a caller uses it. These are the tests that say what the library *does*.

### `tests/test_unit_algorithm` - algorithms

Intent: verify generic sort and binary search helpers using both scalar and struct comparators.

Sub-checks:

- Sorts an integer array and verifies ascending order.
- Binary-searches for an existing and a missing integer.
- Sorts structs using a comparator that sorts by score descending and ID ascending.
- Verifies comparator tie-breaking order.

Failure tip: inspect `src/proven/algorithm.c`. Comparator return convention must stay consistent: callers expect negative, zero, and positive values to drive ordering.

### `tests/test_unit_alloc_check` - an allocator that knows its own blocks

Intent: verify the `alloc_check.h` wrapper (B-040) passes correct use through and refuses misuse at the call, without ever forwarding a refused pointer.

Sub-checks:

- Correct alloc, realloc (the record moves with the block), realloc to 0 and free pass through; live, live-byte and peak counts are exact; bad arguments give an invalid allocator.
- A foreign free, a double free, a realloc of a foreign pointer, a realloc with the wrong old size or alignment, and an allocation past the record each panic (observed through a returning handler), are counted in `faults`, and leave the inner allocator untouched - under ASan a forwarded pointer would be a report.
- The B-023 mistake: a string made through a checked arena and destroyed through a checked heap is refused at the destroy; the right allocator then frees it.
- Without `PROVEN_ALLOC_CHECK`, `proven_alloc_checked` returns the inner allocator itself.
- Planted defects - forwarding a refused free, dropping the old-size check, leaking the block when the record is full - each failed it.

Failure tip: inspect `src/proven/alloc_check.c`.

### `tests/test_unit_alloc_check_on` - alloc_check switched on by its macro

Intent: verify that `PROVEN_ALLOC_CHECK`, defined before the first proven header, makes `proven_alloc_checked` wrap.

Sub-checks:

- The returned allocator is the checker, and it refuses a foreign free.

Failure tip: the `#ifdef` in `proven_alloc_checked`, or a define placed after an include - the manual's first draft of its example did exactly that and the checks were silently off.

### `tests/test_unit_arena` - arena allocator

Intent: verify bump-allocation behavior, alignment, exhaustion, reset, realloc, and zero-copy semantics for the arena allocator.

Sub-checks:

- Initializes an arena over a fixed backing buffer.
- Allocates default-aligned and explicitly 32-byte-aligned blocks.
- Confirms out-of-memory requests fail instead of overwriting the backing buffer.
- Confirms reset releases the whole arena lifetime at once.
- Exercises reallocation and verifies zero-copy or migration semantics according to arena constraints.

Failure tip: inspect `src/proven/arena.c`, especially offset rounding, overflow checks, and reset behavior. Under ASan, any failure is likely a true bounds or lifetime bug.

### `tests/test_unit_array` - growable array

Intent: verify generic array allocation, validation, push/pop, growth, migration, element access, and arena-backed use.

Sub-checks:

- Initializes an array with a typed element size and initial capacity.
- Checks validation catches corrupted length/capacity state.
- Pushes typed values through macros.
- Forces growth and verifies data migrated correctly.
- Pops values and checks boundary rejection on empty pop.
- `PROVEN_ARRAY_POP` checks writable `type *` (or `NULL`/`0`) at compile time, evaluates `arr_ptr` and `out_ptr` once, and checks `sizeof(type) == arr->elem_size` via `proven_array_pop_sized` before mutating length or writing output (mismatch returns `PROVEN_ERR_INVALID_ARG` leaving `len` and sentinel intact).
- Checks invalid get/set ranges.
- Creates an arena-backed array to ensure allocator independence.
- Editing in place (RFC-0009 X-002): 20,000 random `insert` (fresh values and elements of the array itself), `remove_at`, `swap_remove`, `extend` (with a slice of itself), `truncate` and `clear` operations agree with a plain-array model after every step, while one grow in ten is refused by the allocator (a refused grow must leave the array unchanged); indexes past the end are `OUT_OF_BOUNDS`, `truncate` cannot lengthen, and an `extend` source that only partly overlaps the array is `INVALID_ARG`.

Failure tip: inspect `src/proven/array.c`. Growth failures usually mean element-size multiplication, capacity doubling, or realloc failure-atomic behavior changed. Remember that pointers into array storage are invalid after growth.

### `tests/test_unit_buffer_u8str_basics` - buffer and U8 string basics

Intent: verify fixed-capacity buffers, U8 string views, literal construction, append behavior, C-string conversion, and bounds defense.

Sub-checks:

- Creates a buffer through an allocator and appends data.
- Verifies `PROVEN_LIT` computes literal sizes without including the NUL terminator.
- Confirms buffer append rejects out-of-bounds writes.
- Creates a U8 string and appends multiple fragments.
- Converts a slice to a heap-owned C string.
- Confirms explicit C-string conversion, equality helpers, and integer overflow guards.

Failure tip: inspect `src/proven/buffer.c` and `src/proven/u8str.c`. Off-by-one capacity mistakes usually show up here first, especially at exact capacity.

### `tests/test_unit_calendar` - calendars

RFC-0065's `calendar.h`, sixteen calendars.

Sub-checks:

- Every day of a calendar of a few centuries, and of the others every day from 1900 to 2200 and both ends: each date follows the one before, turns back into its day, and a year's months make up the year. A digest of 1900 to 2200 holds the dates that were compared, outside the suite, with ICU, the Hong Kong Observatory's tables, KASI's months and Ho Ngoc Duc's.
- Published dates: new years, holidays, eras' ends, leap months, the tabular Hijri leap years, the years in which tables differ.
- Refusals: dates that do not exist, years without an answer, NULL, a calendar that contradicts itself.

Failure tip: inspect `locale/src/calendar*.c`: the calendar the failing check names.

### `tests/test_unit_numfmt` - numbers with a place's conventions, as a value

Intent: verify numfmt.h (RFC-0058 D-19).

Sub-checks:

- Every preset (C, English, German, French with U+202F, Swiss with U+2019, Indian) on known numbers; groupings of 3, 3-then-2 and 4; a UTF-8 minus; ties to even; infinity; INT64_MIN and UINT64_MAX.
- A short buffer is refused, an exact fit is not; decimals past 340 are refused.
- Reading: separators only between digits, one decimal mark, partial reads with `used`, refusals, overflow; 100,000 integers and 100,000 decimals per preset read back exactly as written.

Failure tip: inspect `fmt/src/numfmt.c`: `group_before`, `localize`, `delocalize`.

### `tests/test_unit_libc_gaps` - bit.h, bytes.h, error names, integer parsing in any base

Intent: verify RFC-0058's first group against naive references.

Sub-checks:

- bit.h: every 8- and 16-bit input and 2 million 32- and 64-bit ones against naive counts, widths, powers of two and rotations; byte swaps and big- and little-endian loads and stores; every zero and out-of-range case (C23 leaves some undefined) has its documented answer.
- bytes.h: the ASCII classes, case and digit values of all 256 bytes; 200,000 views, each ending at its allocation's last byte, searched as memchr, the last byte, strspn, strcspn and strpbrk would by naive loops.
- Every code from PROVEN_OK to PROVEN_ERR_LAST has a distinct name and a message; an unknown code is named as such.
- The u8 integer parser: limits, overflow, bases 2-36 in either case, partial reads, the 0x prefix, signs and refusals; 70,000 random values written in every base and read back.

Failure tip: inspect `include/proven/bit.h`, `include/proven/bytes.h`, `src/proven/bytes.c` (the word-at-a-time loop's tail), `src/proven/error.c` and the parser in `src/proven/u8str.c`.

### `tests/test_unit_coro` - stackless coroutine

Intent: verify coroutine macros preserve caller-owned state across yields and complete after multiple resume calls.

Sub-checks:

- Defines a simulated network fetcher that yields across multiple phases.
- Repeatedly resumes the coroutine from a main loop.
- Confirms final payload value is set after completion.
- Confirms the main loop observed multiple ticks rather than one blocking call.

Failure tip: inspect `include/proven/coro.h`. Coroutine state must live in caller-owned storage and must not be reset between resumes.

### `tests/test_unit_encode` - hex and Base64 by use case

Intent: verify the encodings match RFC 4648's own vectors, that decode is the exact inverse, and that the decoders refuse malformed input and undersized buffers rather than guessing.

Sub-checks:

- Hex, standard Base64, and Base64URL encode the RFC 4648 progression ("", "f", "fo", "foo", "foob", "fooba", "foobar") to the known values - lowercase hex, `=`-padded standard, unpadded `-`/`_` URL form. The vectors were verified against Python's base64/binascii before being trusted.
- Decode inverts encode for both alphabets and padded-or-not; UPPERCASE hex decodes the same; the standard and URL forms of the same bytes decode identically.
- Malformed input is `PROVEN_ERR_INVALID_ENCODING` with nothing committed: odd-length hex, a non-hex or non-Base64 character, embedded whitespace (NOT skipped), bad padding, all-padding.
- An output buffer one byte too small is `PROVEN_ERR_OUT_OF_BOUNDS`, and the refused call writes no partial prefix.
- All 256 byte values round-trip through both hex and Base64.

Failure tip: inspect `src/proven/encode.c`. An encoding mismatch is a wrong alphabet or padding; a decoder that accepts junk is the memory bug the module exists to prevent - it validates the whole input before writing a byte.

### `tests/test_unit_entropy_source` - the entropy source is a thing you can install

Intent: verify the OS CSPRNG is the default on a hosted target, that a caller can replace it, and that a source which *fails* leaves the cryptographic generator inert rather than plausible.

Entropy is the one thing a program cannot compute for itself, so it is a hook rather than a hard-coded call: the OS on a hosted target, a board's TRNG on bare metal. Without it, the ChaCha generator ran everywhere and could be seeded nowhere.

Sub-checks:

- With nothing installed, `proven_random_bytes` already works - that is what "hosted" means - and actually produces bytes.
- An installed source replaces it, and the bytes provably come from *there* (the stand-in counts, so 0,1,...,7 is unmistakable). It feeds `proven_random_u64` too.
- `proven_random_set_source(NULL, NULL)` puts the platform default back: installing a source is not a one-way door.
- `proven_chacha_rng_seed_from_entropy` draws its seed from whatever source is installed, **exactly once** - not per byte - and the resulting keystream is ChaCha over the seed, not the seed echoed back.
- A source that FAILS: `proven_random_bytes` reports the failure rather than papering over it, seeding returns false, and the generator is inert - zeros for every byte well *past* the first block, where a zeroed ChaCha state would otherwise start emitting a fixed, publicly derivable keystream - and its trait is invalid.

Failure tip: inspect `proven_random_set_source` and the source dispatch in `src/proven/random.c`. With no source installed a freestanding build must return `false`, never fall back to a clock-seeded PRNG: that looks like success and is a hole nothing reports.

### `tests/test_unit_error_results` - error and result primitives

Intent: verify the explicit error/result style has stable semantics and no hidden control flow.

Sub-checks:

- Confirms `PROVEN_OK` is accepted as success.
- Confirms representative failures such as `PROVEN_ERR_NOMEM` are rejected as success.
- Builds a successful memory result and verifies both the error and value fields.
- Builds a failed memory result and verifies the error and null value fields.

Failure tip: inspect `include/proven/error.h` and generated/result typedefs. Do not change enum values or result layouts without updating every call site, alias, manual, and test that relies on them.

### `tests/test_unit_float_bigint_divmod` - float big-integer division

Intent: verify the big-integer divide/modulo used by the exact float fallback.

Failure tip: inspect `float/src/decimal_input.c`; a wrong quotient or remainder here silently corrupts the exact arbiter that decides ties.

### `tests/test_unit_float_shortest_format_roundtrip` - shortest formatter round-trip

Intent: verify values formatted by the shortest formatter parse back to the identical bits.

Note: this test existed on disk but was never registered in `nob.c`, so it had never run. It is registered now.

Failure tip: inspect `float/src/float_format.c` and the Grisu3/Dragon4 shortest-digit engines if a value fails to round-trip.

### `tests/test_unit_fmt_f64_accuracy` - float formatter accuracy

Intent: verify fixed-point rounding, scientific carry, and special-value text for floating-point formatting.

Sub-checks:

- Checks normal-path rounding to six fractional digits.
- Checks carry from the fractional tail into the integer part.
- Checks scientific notation carry around the mantissa boundary.
- Checks NaN and infinity text stay stable.

Failure tip: inspect `fmt/src/fmt.c` and `tests/test_unit_fmt_f64_accuracy.c`.

### `tests/test_unit_fmt_custom` - formatting a user-defined type

Intent: verify `PROVEN_ARG_OF(&obj, render)` renders a type the library has never heard of, that width/fill/alignment apply to the rendered result, that a spec the library cannot interpret for that type is refused, that the renderer's own error reaches the caller, and that a non-deterministic renderer is caught.

Sub-checks:

- A `point_t` renders as `(3, -7)` through a renderer that composes - it calls the formatter again, into a stack buffer, with no allocator.
- `{:>12}`, `{:<12}` and `{:*^11}` align it. This is what the measuring pass exists for: the formatter runs the renderer once against a counting sink to learn its width, so a column of user types lines up like any other column, with no scratch allocation.
- `{:x}`, `{:.2}` and `{:+}` on a user type are `PROVEN_ERR_INVALID_FORMAT`. The library has no idea what they would mean; inventing an answer and reporting success is how a formatter starts lying.
- A renderer that returns `PROVEN_ERR_IO` makes the format call return `PROVEN_ERR_IO`; a NULL renderer is `PROVEN_ERR_INVALID_ARG`, not a crash.
- A renderer that emits two bytes on the measuring pass and eight on the real one is rejected, because emitting it would silently break the column it was being aligned into.

Failure tip: inspect `render_custom` and the counting/emitting sinks in `fmt/src/fmt.c`.

### `tests/test_unit_fmt_spec` - format spec grammar

Intent: verify precision, bases, case, alternate form, sign, `char` and `bool` - and that a spec the argument cannot honour is refused rather than ignored.

Sub-checks:

- `{:.3}`, `{:.0}` (no decimals - the engine used to silently rewrite precision 0 to 6), `{:.3f}`, `{:g}` (printf's `%g`) and `{:r}` (the shortest form).
- A float column actually lines up: `{:>9.2}` on 12.5, 100.0 and -3.125.
- `{:x}` `{:X}` `{:#x}` `{:o}` `{:b}` `{:#b}` `{:08x}` `{:#010x}`.
- `{:+}`, `{: }`, and that zero-padding lands **between** the sign and the digits.
- `char` renders as a character (it used to print 90) and `bool` as `true`/`false`.
- Eight specs that must be **refused**, not ignored.
- A width of 200 produces exactly 200 characters - the first version of the renderer assembled the padded number in a 128-byte buffer and silently produced 127 while returning OK.
- Every pre-existing spelling still means what it meant.

Failure tip: inspect the spec parser and `render_integer` / the float case in `fmt/src/fmt.c`.

### `tests/test_unit_sign` - sign.h, der.h, aes.h, PBKDF2: public signing crypto

Intent: verify the strict DER reader and the writer, PBKDF2 and HMAC-SHA-1 against published vectors, and RSA and P-256/P-384 keys read from PEM and DER or made from parts, signing deterministically (RFC 6979 A.2.5) and verifying both ways.

Sub-checks:

- DER read: an indefinite length, a long form for a short length, a leading zero length byte, a length past the input and a high tag refused with nothing taken; a two-byte length; INTEGERs minimal and non-negative (00, 7f, 0080, 010000 read; 80, 007f, empty and another tag refused); 64-bit overflow; BIT STRING unused bits that must be zero.
- DER write: a nested element over 127 bytes read back by the reader; a SET OF of four given out of order comes out in X.690 11.6 order; too small a buffer, more than 16 deep, an element left open and one closed twice are reported once at the end.
- PBKDF2: RFC 6070's four SHA-1 cases (to 4096 iterations, a 25-byte output), RFC 7914's SHA-256 case, SHA-512 and SHA-384 cases computed with Python's hashlib; zero iterations, an empty output and an unknown hash refused. HMAC-SHA-1: RFC 2202 cases 1 and 6.
- EC keys: RFC 6979 A.2.5's key gives the RFC's point and signature byte for byte; the DER form and the raw one verify, a changed bit and a short signature do not; the SubjectPublicKeyInfo is 91 bytes and verifies; ECDSA over a SHA-1 digest; a zero scalar, the order, a short scalar and a non-curve refused. The TLS tests' P-256 key from "PRIVATE KEY" and "EC PRIVATE KEY" is one key and verifies under its certificate. A P-384 key written as SEC1 and PKCS #8 with der.h, read from PEM and both DERs, signs the same bytes each way; a SEC1 key whose public point is not its own, an Ed25519 key, an encrypted key and DER that is no key are refused.
- RSA keys: the TLS tests' 2048-bit key from PKCS #8 and PKCS #1, and the same made from its parts, give the same v1.5 signature (deterministic, blinded); it verifies here, by the TLS engine's code and under the SubjectPublicKeyInfo, which is byte for byte its certificate's; v1.5 over SHA-1; PSS signatures differ by their salt and verify; a wrong qInv refused when the key is made; d optional; no generator, and a 1024-bit key, refused.
- Certificate purposes: leaves of one CA with codeSigning (with SKI and AKI read back), serverAuth, none, a critical timeStamping, a non-critical one and a critical one with codeSigning too: only the codeSigning leaf may sign code, only the critical timeStamping-alone leaf is a TSA, no purposes still means any for a server.
- RSA, v0.111.0: `PROVEN_SIGN_RSA_PKCS1_RAW` signs 36 bytes as they stand, verified by the internal code and by `proven_verify_rsa`, other bytes refused, more than the modulus less 11 refused; `proven_rsa_encrypt_pkcs1` gives the modulus's length, the same bytes for the same random bytes and other ones for others, and refuses a long message, short random bytes and too little room.
- AES-CBC: NIST SP 800-38A F.2 for 128-, 192- and 256-bit keys, encrypted whole and decrypted in two calls, with the processor's AES and with the bitsliced one; with a key prepared once (`proven_aes_cbc_key_t`), both ways in one and two calls; a 20-byte key and a partial block refused. PKCS #7: seven last blocks, valid and not.

OpenSSL 3.5 agreed outside the suite (by hand, 2026-11-03): its 3072-bit RSA, P-256 and P-384 keys in PKCS #8, PKCS #1 and SEC1 were read; v1.5 signatures over SHA-256 and SHA-1 were identical to its own; each side verified the other's PSS and ECDSA signatures.

Failure tip: inspect `crypto/src/der.c`, `crypto/src/sign.c`, `crypto/src/aes.c`, `proven_pbkdf2` in `crypto/src/hmac.c` and the EKU and key-identifier code of `crypto/src/cert.c`.

### `tests/test_unit_der_ber` - der.h: BER to DER

Intent: verify `proven_der_from_ber` (RFC-0044, v0.112.0): the rewrite PKCS#12 files exported by Windows need, and the inputs refused, as the converter rubrapack used before it.

Sub-checks:

- Rewritten: DER left as it is; an indefinite SEQUENCE made definite; a long length made short; a constructed OCTET STRING of two pieces joined, pieces themselves constructed and an empty piece; context and SET tags kept.
- Not rewritten: a SET's elements keep their order; a constructed BIT STRING stays constructed (with a definite length).
- Refused with `PROVEN_ERR_INVALID_FORMAT`: bytes after the element, a high-tag-number tag, an indefinite primitive, a 5-byte length, a length past the input, a missing end-of-contents, a piece of a constructed OCTET STRING that is not one, one byte, nothing.
- Depth: `PROVEN_DER_BER_MAX_DEPTH` levels below the outermost are read; one more is refused.
- The buffer: an empty one measures (OUT_OF_BOUNDS with the size), too small gives the size, exactly enough succeeds; NULL `len` and an ill-formed view are INVALID_ARG; 70,000 bytes under an indefinite SEQUENCE come out a byte longer than they went in, and `proven_der_read` reads the result.

### `tests/test_unit_sha3` - sha3.h: SHA-3 and SHAKE

Intent: run NIST's published cases for the four SHA-3 digests and both SHAKE functions through the public functions, whole and in pieces, and refuse what each call says it refuses.

Sub-checks:

- Published vectors (NIST's ACVP server, whole-byte cases copied into `tests/test_unit_sha3_vectors.h`): SHA3-224/256/384/512 and SHAKE128/256 with messages from empty to past a block, at each side of the block's end, and SHAKE outputs of 16 to 512 bytes; one-shot, and with the message and SHAKE's output cut in two at every point; nothing written past the output; a finished SHA-3 state is all zeros.
- NIST's Monte Carlo chain, its first 1,000 hashes, for each of the six.
- SHAKE: 700 bytes read in pieces of every size from 1 to 340 equal one call's; one-shot outputs of 0 to 340 bytes are its beginnings; in place; SHAKE256 differs from SHAKE128.
- Misuse: every digest length from 0 to 100 but 28, 32, 48 and 64, and null pointers with a size, are `PROVEN_ERR_INVALID_ARG`; a SHAKE message after output began, and a state never begun, `PROVEN_ERR_INVALID_STATE`; a refused call leaves the state and the output as they were.

Failure tip: a wrong one-shot digest points at the permutation, the rate or the domain byte in `crypto/src/sha3.c`; digests wrong only in pieces at the positions `sponge_absorb` and `sponge_squeeze` keep.

### `tests/test_unit_mlkem` - mlkem.h: ML-KEM

Intent: run published keys and ciphertexts of ML-KEM-512, 768 and 1024 through the public functions, show that a changed ciphertext gives the other secret FIPS 203 defines and no error, and refuse every malformed key.

Sub-checks:

- Published vectors (`tests/test_unit_mlkem_vectors.h`): key pairs from seeds of NIST's ACVP server and of Project Wycheproof (a matrix that needs unusually many draws), compared by hash; ACVP ciphertexts that are genuine, changed, and decrypting to a message they were not made from; nothing written past a key.
- 100 exchanges a set, drawn from SHAKE128: the hash over every key, ciphertext, secret and rejection secret is the one OpenSSL 3.5 computes; both sides agree each time; 64 random bytes a key pair and 32 an encapsulation, no more.
- One bit changed in every thirteenth byte of a ciphertext, and in its last: `PROVEN_OK`, another secret, the same one twice, and SHAKE256 of z and the ciphertext.
- A decapsulation key whose public part or hash changed is `PROVEN_ERR_INVALID_FORMAT`; so is an encapsulation key with 3329 or 4095 at any position, while 3328 is taken. A refusal zeroes the secret and leaves the ciphertext buffer alone.
- Misuse: wrong lengths, buffers a byte short, overlaps of one byte, null pointers, an unset generator, unknown sets - each its documented error, nothing written and nothing drawn.

Failure tip: a wrong key points at sampling, the NTT or the 12-bit encoding in `crypto/src/mlkem.c`; right keys and a wrong 100-exchange hash at encapsulation or compression; only changed ciphertexts wrong at the comparison in `proven_mlkem_decaps`.

### `tests/test_unit_ristretto255` - ristretto255 (internal)

Intent: hold the internal ristretto255 group, which OPAQUE will use, to RFC 9496's appendix A and to another implementation.

Sub-checks:

- The four constants by their definitions; RFC 9496 A.4 (square root of a ratio), A.1 (0 to 15 times the generator, by the table and by the general walk, read and written back), A.2 (29 encodings refused, the output zeros) and A.3 (eleven elements from 64 bytes). The vectors are in `tests/test_unit_ristretto255_vectors.h`.
- An element's encoding with the 256th bit set is refused.
- Scalars count modulo the order L: L, L + 1 and 2^256 - 1 in both multiplications, in reduction and in inversion.
- 200 elements, scalars, inverses and products hash to what libsodium 1.0.18 computes; 1 / k undoes k each time; the four points of an element, scaled or not, encode alike.

Failure tip: A.4 failing points at `fe_sqrt_ratio`, on which the rest stands; A.1 alone at `ris_encode`, A.2 alone at `ris_decode`, A.3 alone at `ris_map`; only the chain, at the scalar functions.

### `tests/test_unit_oprf` - OPRF (internal)

Intent: hold the internal OPRF (RFC 9497, mode 0, ristretto255-SHA512), which OPAQUE will use, to the RFC's vectors and to a second writing of it over libsodium.

Sub-checks:

- RFC 9497 A.1.1: the key from the seed, and both exchanges, each message and the output.
- 201 exchanges, inputs and infos of 0 to 199 bytes and of 65,535, hash to what the same steps over libsodium 1.0.18 give; another blind gives the same output each time.
- Refused, with outputs of zeros: a blind of zero, an input or an info of 65,536 bytes, an evaluated element that is the identity or no element.
- Outputs may be written over inputs.

Failure tip: the key alone wrong points at `DST_KEY` or the counter; the blinded element at `expand64` or `DST_GROUP`; the output alone at `proven_crypto_oprf_finalize`; only the chain, at an input's length. If `test_unit_ristretto255` fails too, start there.

### `tests/test_unit_opaque` - opaque.h: OPAQUE

Intent: hold OPAQUE (RFC 9807) to the RFC's vectors, and show that nothing but the right password, on both ends' same terms, ends in a login.

Sub-checks:

- RFC 9807 C.1.1 and C.1.2, every message and key, through the public functions with a generator that gives out the vector's bytes; C.2.1, the answer for an account that does not exist. The vectors are in `tests/test_unit_opaque_vectors.h`.
- Two logins agree on a different key each; the export key is the registration's; the context is the login's alone.
- Refused as one error, with zeroed outputs and wiped states: a wrong password, no account, another credential identifier, context or identity, the identities swapped, and each byte of KE1, KE2, KE3 and the stored record with one bit changed.
- A state used twice, or for the other exchange; the stretching function's error; the identity element wherever one comes in; bad arguments; a generator that gives zeros.
- The server's secrets written and read back; every byte of the key pair damaged.
- Argon2id: salt of 16 zeros and 64 bytes out; other parameters end the password.

Failure tip: if `test_unit_oprf` fails too, start there. The record alone wrong points at `open_envelope`, KE2 up to its last 64 bytes at `mask`, the MACs and session key at `key_schedule` in `crypto/src/opaque.c`.

### `tests/test_unit_blake2b_argon2` - blake2.h BLAKE2b and argon2.h: Argon2id

Intent: run the published BLAKE2b and Argon2id vectors through the public functions, with Argon2id cases from an independent implementation for what the published ones do not reach, the limits, the allocator contract, and malformed PHC strings.

Sub-checks:

- BLAKE2b: RFC 7693 Appendix A (`"abc"`, 64 bytes) and the Appendix E self-test's grand hash; all 256 cases of the BLAKE2 reference keyed KAT file (`blake2b-kat.txt`, copied) one-shot and split in two at every point; bad lengths and null pointers `PROVEN_ERR_INVALID_ARG`.
- Argon2id, published: RFC 9106 section 5.3 (4 lanes, secret and associated data; the same tag as the reference implementation's `kats/argon2id`, which adds the memory after each pass); the eight Argon2id cases of the reference implementation's `src/test.c` (phc-winner-argon2: 256 KiB to 256 MiB, 1 to 4 passes, 1 and 2 lanes) - the raw hash; for all but the 256 MiB case the PHC string written byte for byte and the reference's PHC string verified; a wrong password `PROVEN_ERR_UNTRUSTED` (the 256 KiB cases).
- Argon2id, generated (OpenSSL 3.5's `ARGON2ID` KDF, marked so in the vectors header): the minimum memory and output, memory not a multiple of 4 x lanes, 5 and 16 lanes, outputs of 33, 65, 96, 97 and 1024 bytes, an empty password, a 64-byte salt, 4 MiB, and 64 MiB with 3 passes and 1 lane (rubraspice's settings).
- In place: a key derived into the password's own buffer, or the salt's, equals one derived into a separate buffer.
- Limits and memory: lanes 0 and 17, passes 0 and 1025, memory under 8 x lanes or over 4 GiB, output 3 and 1025, salt 7, null pointers and an empty allocator are `PROVEN_ERR_INVALID_ARG` with the output zeroed; 103 KiB over 3 lanes asks the allocator once for 96 KiB and frees it wiped; a refusing allocator is `PROVEN_ERR_NOMEM`; 4 GiB is asked for whole (refused by the test's allocator) on a 64-bit build and is `PROVEN_ERR_OVERFLOW` on a 32-bit one.
- PHC strings: other variants and versions, a missing version, leading zeros, a sign, reordered or extra parameters, a number over 32 bits, padding, URL-safe or non-canonical Base64, trailing bytes and missing parts are `PROVEN_ERR_INVALID_FORMAT`; parameters, a salt or a hash outside the limits `PROVEN_ERR_INVALID_ARG`; a cost over the caller's `limit` (memory, passes or lanes) `PROVEN_ERR_LIMIT` with nothing allocated, at the cap or with no field set verified; a string hashed with a secret verifies with it and not without; a buffer without room for the NUL is `PROVEN_ERR_OUT_OF_BOUNDS` and left empty; the longest salt and hash fit `PROVEN_ARGON2_PHC_MAX`.

### `tests/test_unit_pkcs12` - pkcs12.h: PKCS #12 stores read and written

Intent: read stores that keytool and OpenSSL wrote into the key and certificates an independent reader (Python's `cryptography`) gets from them, refuse every unsupported or damaged store with its code and reason, keep to the iteration caps, and read back what `proven_pkcs12_write` writes.

Sub-checks:

- Reading: keytool (JDK 21) defaults, the same store as BER (outside, and at every level with its MAC recomputed), an RSA store with PRF HMAC-SHA1 and -SHA512 and a SHA-384 MAC; OpenSSL 3.5 with a SHA-512 MAC and AES-128/192, a SHA-1 MAC, a plain key bag, a password past U+FFFF with two certificates, the empty password, no MAC (allowed); two keys picked by alias; no MAC and nothing encrypted; no certificate with the key's localKeyID (`key_cert_matched` false); the empty password as a zero view. Key and certificates compared byte for byte, the key's own certificate first; nothing left allocated; the output of three stores loaded by `proven_pkey_parse` (keytool's 67-byte EC key, an RSA key) and `proven_cert_parse`.
- Refusals: a wrong password (`UNTRUSTED`), the empty one and a non-empty one confused, RC2 and 3DES (`OLD_PBE`), no MAC by default, a wrong password without a MAC, two keys without an alias, an unknown alias, a password that is not UTF-8, a key file and nothing given as a store, NULL pointers and an invalid allocator.
- Caps: an iteration count over `max_iterations`; `max_work` equal to the MAC's count, where the right password is `LIMIT` and a wrong one `UNTRUSTED` (the MAC is decided before any decryption); exactly enough work; more certificates than `max_certs`.
- Damage: every truncation of a store refused with a reason; every single-bit change refused or (outside every checked byte) read the same; on two stores without a MAC, where every byte reaches the bag, attribute and PBES2 readers, every truncation and three bit changes per byte: no crash, `*out` empty on an error, nothing left allocated.
- Allocation: each allocation of a read and of a write refused in turn: `PROVEN_ERR_NOMEM` and nothing left allocated.
- Writing: PEM and DER inputs, an alias, an ASCII and a non-ASCII password, one iteration; read back to the same key and certificates, a wrong password refused by its MAC; an "EC PRIVATE KEY", no certificate, a certificate as the key, iterations over the cap, an empty or invalid password, no generator and NULL pointers refused. (That `openssl pkcs12 -info` and `keytool -list` open the output was checked by hand when it was built.)

Failure tip: inspect `crypto/src/pkcs12.c`: `p12_mac` and `p12_kdf` for a MAC that does not match, `p12_decrypt` for PBES2 parameters, `p12_count` for the caps, and the held-buffer list in `proven_pkcs12_read` for leaks.

### `tests/test_unit_blake2s_xchacha` - blake2.h and XChaCha20-Poly1305: what WireGuard adds

Intent: run the published BLAKE2s and XChaCha vectors through the public functions, with incremental splits, the HMAC/HKDF uses WireGuard makes of BLAKE2s, forgeries and errors.

Sub-checks:

- BLAKE2s: RFC 7693 Appendix B (`"abc"`) and the Appendix E self-test's grand hash; all 256 cases of the BLAKE2 reference keyed KAT file (`blake2s-kat.txt`, copied) one-shot and split in two at every point; a byte at a time over 1024 bytes; 16 bytes out is not a prefix of 32; bad lengths and null pointers `PROVEN_ERR_INVALID_ARG` with nothing written; `final` wipes the state.
- HMAC-BLAKE2s, KDF and mac1 (generated cases, marked so in the vectors header, from Python's `hmac` and `hashlib`): HMAC for keys under, at and over a block; `proven_hkdf` with the chaining key as salt and no info equals WireGuard's Kdf1..Kdf3 written out from their definition; mac1 as keyed 16-byte BLAKE2s; ECDSA's nonce, RSA PSS and PKCS #1 verification, `proven_pkey_sign` and `proven_verify_spki` refuse `PROVEN_HMAC_BLAKE2S` (the last two sign and verify the same digest with SHA-256); PBKDF2 takes it.
- HChaCha20 and XChaCha20-Poly1305: the draft's section 2.2.1 and A.3.1 vectors; generated cases (libsodium) around the block size seal, in place too, and open; a changed tag or nonce byte is `PROVEN_ERR_UNTRUSTED` with zeros left.

### `tests/test_unit_aead_kex` - aead.h, kex.h: the crypto the network library uses

Intent: run the published AEAD, AES, X25519 and Ed25519 vectors through the public functions with their errors, agree ECDH and finite-field DH keys both ways, check ECDSA from a scalar against a key's own signature, and the hashes' compression functions against the hashes.

Sub-checks:

- ChaCha20-Poly1305: every case of test_unit_crypto's set (RFC 8439 section 2.8.2 first) seals to the expected bytes and tag and opens; a changed tag is `PROVEN_ERR_UNTRUSTED` with zeros left; every ChaCha20 keystream case.
- AES-GCM: every case with a 16- or 32-byte key seals and opens, a changed tag refused leaving zeros; every one-block case (FIPS 197) through `proven_aes_encrypt_block`; a 24-byte key and null pointers `PROVEN_ERR_INVALID_ARG`.
- X25519 and Ed25519: every case of the set (RFC 7748 section 6.1 and RFC 8032 section 7.1 first); an all-zero peer `PROVEN_ERR_UNTRUSTED`; a changed signature refused.
- ECDH on P-256 and P-384: two keys agree both ways; a point off the curve `PROVEN_ERR_INVALID_FORMAT`, too little room `PROVEN_ERR_OUT_OF_BOUNDS`, a zero scalar `PROVEN_ERR_INVALID_FORMAT`.
- ECDSA from a scalar: the same bytes as `proven_pkey_sign` with the same key (RFC 6979), verified; a 20-byte digest signed and verified.
- Finite-field DH over ffdhe2048: both sides agree; another prime `PROVEN_ERR_UNSUPPORTED`, peer values 1 and p-1 `PROVEN_ERR_INVALID_FORMAT`.
- Compression functions: one hand-padded block of "abc" from each initial state gives SHA-256's, SHA-512's, SHA-1's and MD5's own digest.
- RFC-0068: an AES-GCM or ChaCha20-Poly1305 open past the block counter's limit `PROVEN_ERR_INVALID_ARG` (64-bit hosts); a raw ChaCha20 stream that would wrap panics, its last block does not; Ed25519 signing with a wrong public key passed gives the seed's own signature.

Failure tip: inspect `crypto/src/aead.c`, `crypto/src/kex.c`, `crypto/src/dh.c` and the v0.111.0 functions at the end of `crypto/src/sign.c`; the arithmetic itself is `test_unit_crypto`'s business.

### `tests/test_unit_aead_stream` - aead_stream.h: streaming AEAD (Tink AES-GCM-HKDF and age STREAM)

Intent: verify Tink AES256-GCM-HKDF-SHA256 and age v1 STREAM (16- and 32-byte keys) against deterministic known-answer vectors computed by a second implementation over OpenSSL (Python's `cryptography`), incremental and one-shot equivalence, exact in-place mode, partial-overlap refusal, STREAM attack rejection in both formats, output zeroing and `open_all` full prefix wipe, 2^32 segment counter limit, and the argument/state/bounds matrix.

Sub-checks:

- Known answers: Tink, an empty message and 20 bytes with associated data; age, an empty message and 20 bytes under a 16-byte key and 20 bytes under a 32-byte key; the SHA-256 of three longer streams (two and three Tink segments, two age segments).
- In place: a segment sealed and opened over itself; a partial overlap, and any overlap in the one-shot calls, `PROVEN_ERR_INVALID_ARG`.
- Attacks on a Tink stream of three segments: a bit changed in the header, salt, nonce prefix, a ciphertext or a tag; a wrong key and wrong associated data; ten truncations; a segment dropped; an empty last segment added; the last flag moved; a refused stream stays refused.
- Attacks on both formats, on a stream of four segments whose two middle ones have the same length: the two swapped, either one in place of the other, one given twice, one or both dropped, the last given twice, the stream cut at every segment boundary; a bit changed at both ends of the ciphertext and of the tag of every segment; another stream's header, and another stream's segment, under the same key; a middle segment called last, and a full-length last one called a middle one. The same pieces put together in order open. Every refusal is `PROVEN_ERR_UNTRUSTED` with a length of 0 and no plaintext left.
- Limits and arguments: a Tink segment past the 2^32nd `PROVEN_ERR_LIMIT`; keys, segment sizes, associated data with age, a missing generator, short buffers (the stream stays usable), calls after the end; the size helpers at their edges.

Failure tip: inspect `crypto/src/aead_stream.c`: `make_nonce` for a swapped, duplicated or dropped segment or a moved last flag, `proven_aead_stream_open` for a changed bit, `proven_aead_stream_open_all` for plaintext left behind, `proven_aead_stream_opened_size` for a cut stream; the ciphers themselves are `test_unit_aead_kex`'s business.

### `tests/test_unit_fmt_to` - fmt: string precision, argument counts, proven_fmt_to

Intent: verify `{:.N}` on strings keeps at most N bytes and no partial UTF-8 character, `proven_fmt_arg_count` gives the count a call must pass, and `proven_fmt_to` uses all bytes and cuts between characters.

Sub-checks:

- `{:.2}`, `{:.5}` and `{:.0}` on `"abc"`; width and alignment on what is kept (`{:6.2}`, `{:<6.2}`, `{:*^6.2}`).
- A text of one-, two-, three- and four-byte characters cut at every N from 1 to 11 and at 40, as a C string and as a view: each cut back to a whole character. A C string with no NUL within N is not read past it; bytes that are not UTF-8 are cut at N; a NULL C string is empty. A C string that starts at the output buffer's end is formatted, one that starts at its last byte refused as the output's own (v0.112.3: the empty-range alias check took the end too, and gcc 16's stack layout put the test's own array there).
- A precision on an integer or a char is still `PROVEN_ERR_INVALID_FORMAT`; a float's above 60 `PROVEN_ERR_OUT_OF_BOUNDS`; a string's of 300 keeps 300 bytes.
- `proven_fmt_arg_count` on twelve formats - none, escaped braces, automatic, positional, both, with specs - and `PROVEN_ERR_INVALID_FORMAT` for `{`, `}` and `{:q}`; a call one argument short or over writes nothing and says `PROVEN_ERR_INVALID_ARG`; `{1}` with two arguments is allowed.
- `proven_fmt_to`: a whole line with `written` and `required`; cut at `cap` between characters, and before a character that would be split; a buffer of one byte holds one data byte; a format error reports zero written; `cap` 0 with no buffer measures; a buffer of NULL with a size is refused. `proven_u8str_append_fmt_trunc` also cuts between characters.

The panic of a library built with `-DPROVEN_FMT_CHECK_ARGS` is not in the suite (the suite's library is built without it); it was checked by hand for too few, too many and a positional index past the arguments.

Failure tip: inspect `fmt_utf8_whole`, the CSTR and STR_VIEW cases of `render_arg`, `proven_fmt_arg_count` and `proven_fmt_to_v2_internal` in `fmt/src/fmt.c`.

### `tests/test_unit_fmt_scientific` - the `{:e}` scientific float form

Intent: verify `{:e}` renders always-scientific notation (mantissa, default six fractional digits, signed two-digit-minimum exponent, half-to-even rounding) digit-for-digit like `printf %e`, that `{:.Ne}` honours a chosen precision, that it forces scientific where `{:f}`/`{:g}` would not, and that `{:e}` on a non-float is refused.

Failure tip: inspect the `{:e}` branch in `fmt/src/fmt.c` and `PROVEN_FLOAT_FORMAT_MODE_SCIENTIFIC` in `float_format.c`. Every expected value is exactly `printf %e`.

### `tests/test_unit_fmt_general` - printf's `%g`, `{:r}`, and the scanner's float letters

Intent: verify `{:g}`, `{:.Ng}`, `{:G}`, `{:E}` and `#` render as printf does, digit for digit; `{:r}` gives the shortest form that reads back; the printf letters spell infinity and NaN as printf does; the scanner reads a double under the float letters.

Sub-checks:

- 660 vectors (`tests/test_unit_fmt_general_vectors.h`, C17 7.21.6.1 as Python writes it, equal to glibc 2.41 on every row): the fixed/scientific boundaries, rounding that carries (999999.5, 9.9999995), zeros, subnormals, DBL_MAX, precisions 0 to 20, `G`, `#`, `E`.
- `#g` where glibc loses the zeros (999999.5: C17's `1.00000e+06`, not glibc's `1.e+06`).
- Width, sign and zero fill on the result.
- `inf`, `-inf`, `nan`, `-nan`, `INF`, `NAN`; space padding under a `0` flag; `{}` and `{:r}` still `Inf`/`NaN`.
- Refused: precision or `#` on `{:r}`, `#` on `{}`, a float letter on an integer, string or bool.
- `PROVEN_FLOAT_FORMAT_MODE_GENERAL` directly: default, precision 0, `alternate`, `uppercase`, `printf_specials` off, a buffer too small, a negative precision.
- The scanner: `{:g}`, `{:E}`, `{:f}`, `{:e}`, `{:G}` on doubles (`1e+06`, `-inf`, `nan`), refused into an `int`; 2,000 random doubles written with `{:r}` and read with `{:g}`, bit for bit.

Failure tip: a vector row names its spec and value - compare with printf on the same double; inspect `proven_float_format_g_exact` in `float/src/float_format.c`, the type letters in `fmt/src/fmt.c`, `placeholder_len` in `fmt/src/scan_float.c`.

### `tests/test_unit_fmt_fastpath` - formatter truncation comparison

Intent: compare truncating fixed-capacity formatting against the growable reference path for exact-fit, truncation, malformed format, and excess-argument cases.

Sub-checks:

- Checks exact-fit truncation output matches the reference path.
- Checks over-capacity truncation keeps the same prefix bytes and counts.
- Checks excess-argument validation.
- Checks malformed-format validation.

Failure tip: inspect `fmt/src/fmt.c` and `tests/test_unit_fmt_fastpath.c`.

### `tests/test_unit_foundation` - foundation primitives

Intent: verify the core error and checked-arithmetic assumptions used by all higher-level modules.

Sub-checks:

- Confirms `PROVEN_IS_OK` and `proven_is_ok` classify success and failure correctly.
- Confirms checked add detects overflow and preserves the wrapped C result where the C23 checked-arithmetic API says it should.
- Confirms checked subtract detects underflow.
- Confirms checked multiply detects overflow and succeeds for safe products.
- Confirms simple result structs can carry both an error and a value.

Failure tip: inspect `include/proven/error.h` and the `PROVEN_CKD_*` definitions in `include/proven/types.h`. If this test fails, avoid debugging later modules until the foundation behavior is fixed.

### `tests/test_unit_fs_advanced` - advanced filesystem

Intent: verify directory lifecycle, nested file creation, rename/move, listing, sorting expectations, and cleanup.

Sub-checks:

- Removes stale test directories from earlier failed runs.
- Creates a directory.
- Creates multiple files inside it.
- Renames/moves one file.
- Lists directory entries into a library array.
- Confirms expected files are present.
- Releases listed strings and removes test files/directories.

Failure tip: inspect `fs/platform/proven_sys_fs.c` for directory iteration and path handling. On failure, check whether cleanup from a previous run left permissions or stale entries behind.

### `tests/test_unit_fs_basic` - basic filesystem

Intent: verify hosted file open, write, read-all, size queries, and absolute-path classification.

Sub-checks:

- Opens a temporary file for create/write/truncate.
- Writes known content and checks byte count.
- Reads the whole file and checks size and byte equality.
- Reopens the file and queries its size.
- Verifies an exclusive create over the existing file is `PROVEN_ERR_EXISTS` and a missing name opened for reading is `PROVEN_ERR_NOT_FOUND` (RFC-0009 X-009).
- Verifies absolute path classification for POSIX, drive-letter Windows paths, UNC paths, and extended Windows paths.

Failure tip: inspect `fs/src/fs.c` and `fs/platform/proven_sys_fs.c`. If only Windows path cases fail, check path-prefix parsing rather than POSIX filesystem behavior.

### `tests/test_unit_fs_metadata_perms` - filesystem metadata and permissions

Intent: verify hosted permission and locking-related filesystem behavior stays explicit and isolated behind the PAL.

Sub-checks:

- Creates a temporary file.
- Changes permissions to read-only and back when the platform supports it.
- Opens files for write where needed.
- Acquires and releases advisory locks where supported.

Failure tip: inspect `fs/platform/proven_sys_fs.c`. Permission and locking semantics are OS-dependent; keep differences in PAL code and avoid assuming POSIX behavior on every target.

### `tests/test_unit_hash` - hashing by use case

Intent: verify each hash does what its use case requires - FNV-1a spreads and is order-sensitive, keyed SipHash is a different function under a different key, CRC-32 matches the shared check value, and SHA-256 matches the official vectors and is chunking-independent.

Sub-checks:

- FNV-1a: distinct inputs hash apart, the empty view hashes to the FNV offset basis, and a one-byte change moves the hash.
- SipHash-2-4: two keys give two functions for the same bytes; the reference key/message vectors from the paper match (verified against the little-endian readings, which caught a big-endian transcription in the test itself).
- CRC-32: `"123456789"` is `0xcbf43926`, and `proven_crc32_update` chained over chunks equals the one-shot over the whole.
- CRC-32 slicing-by-8 (RFC-0009 P-101): for every offset 0-7 and lengths 0-40 then every 37th to 1090, the one-shot CRC and a two-chunk split equal the CRC fed one byte per call (which uses only the single table); the 44-byte fox sentence matches zlib's `0x519025e9`.
- CRC-32 folded by carry-less multiply: for every offset 0-15 and length 0-1100, the one-shot and a two-chunk split equal the tables' answer (`proven_crc_force_portable_`); on x86 the folding is taken exactly when the processor has PCLMULQDQ (its self-test passed); bytes 0-255 four times match zlib's `0xb70b4c26`.
- CRC-64/XZ: the empty input, `"a"`, `"123456789"` (`0x995dc9bbdf1939fa`) and the pangram match Python's `lzma` (CHECK_CRC64); three chunks equal the one-shot; eight bytes at a time against one, and the folding against the tables, for every offset 0-15 and length 0-1100; bytes 0-255 four times match `0xd51fb58dc789c400`.
- SHA-256: the two NIST example vectors and the empty-input digest match; a streamed `init`/`update`/`final` over arbitrary chunk boundaries equals the one-shot; `to_hex` is 64 lowercase hex characters, NUL-terminated.
- Every entry point guards a `{NULL, size>0}` view the way SHA-256 does, rather than dereferencing it.

Failure tip: inspect `src/proven/hash.c`. The algorithms are implemented from their specifications; a KAT mismatch means a rotation, round count, or endianness is off.
- An empty update - `{NULL, 0}` - after a partial block leaves SHA-256 unchanged (v0.112.0; UBSan once reported pointer arithmetic on NULL there).

### `tests/test_unit_deflate` - DEFLATE, zlib and gzip, both ways

Intent: verify `deflate.h` - decompression against what zlib made and what zlib refuses, compression by getting the input back, and both on input that is cut short, changed, or fed in pieces.

Sub-checks:

- 93 streams made by zlib 1.3.1 (every level and strategy, small windows, sync flushes inside, raw, zlib and gzip) over a corpus the test rebuilds from the same rules as the generator: each decompressed in one call, a byte in and a byte out at a time, and in steps of 7 and 13, to the same bytes, with the CRC-32 and length the generator recorded; fed in steps into room exactly the data's size and still reported as ended; exactly enough room accepted and one byte less `PROVEN_ERR_OUT_OF_BOUNDS`; bytes after the stream left unconsumed; a stream cut by a byte `PROVEN_ERR_INVALID_FORMAT`, also when the room is exactly the data's size.
- Ten hand-built streams that are odd and that zlib accepts - length code 284 with all its extra bits, a block with one code, no distance codes, one distance code, lengths sent with each repeat code, a gzip header with every optional field, a zlib header with a small window, an empty stored block - accepted with zlib's output.
- Thirty hand-built streams that zlib refuses, each refused the same way in one call and a byte at a time: a reserved block type, a stored length that disagrees with its complement, symbols and distance codes outside the alphabets, a distance before the first byte, too many codes, an incomplete or over-subscribed code of each kind, a repeat with nothing before it or past the end, no end-of-block code, bits that are no code, and each defect of the zlib and gzip wrappers including both checksums (a preset dictionary is `PROVEN_ERR_UNSUPPORTED`).
- Streams built in the test: a stored block of 65,535 bytes and one more byte; a match of 258 at distance 32,768, and the same with one byte less before it refused; a hundred matches at distance 1 giving 25,801 equal bytes, and refused into 25 bytes with the byte after the buffer untouched.
- More built in the test, for the table-driven decoder: forty thousand stored bytes and then a match at 32,768, read in two calls, so that the first leaves more than a window behind it; a dynamic block that holds only its end, and the same with a run of code lengths that passes the number announced - refused whole and a byte at a time.
- The fixed code's tables in `codec/src/deflate_tables.h`, which are generated, made again from the lengths RFC 1951 gives: the counts, the order of the symbols, and all 512 and 32 entries.
- Pieces of every size: the corpus, and 32,000 bytes of noise written twice (checked to compress to little more than once, so the far matches are in the stream), at levels 1, 5 and 9, decompressed through 104 combinations of input piece (1 to 70,000 bytes) and output piece (1, 2, 3, 8, 9, 257 to 266, 300, 16,384, 40,000, 70,000) - over 3,000 runs, each giving the data back.
- What a call writes and does not report: every corpus item decompressed five bytes of input at a time into all the room there is - after each call nothing is written further than seven bytes past what it reported, and within those seven some bytes were (72 in 990 calls), which is the case the header describes.
- Every proper prefix of the short streams (over a thousand) is `PROVEN_OK`, not done, and what it produced is the start of the data; every single-bit change of them (over eight thousand) gives an error or data inside the space given.
- 363 round trips: eleven kinds of data, levels -1 to 9, windows of 9, 12 and 15 bits, the three framings in turn - the data comes back and the compressed size is within `proven_deflate_bound`; the corpus shrinks to less than an eighth at the default level.
- Compression in steps of 1, 3, 1000 and 70,000 bytes into buffers of 1, 7, 5 and 70,000, through one compressor reset between streams; input after a finish is `PROVEN_ERR_INVALID_STATE`.
- Flushing: four messages each sent with a sync flush - the output ends in `00 00 ff ff`, decompresses to the message when cut there and the four bytes are fed after, a repeated message takes less than half the bytes, a flush with nothing new produces nothing, and the stream is never done.
- Two gzip members in sequence: done at the end of the first with the position reported, nothing taken until reset, then the second; an error repeated on every call until reset.
- Arguments: unknown framings, levels and windows, missing allocators, null buffers with a length, missing out-parameters, an unknown flush; no input and no room is `PROVEN_OK` with no progress; a buffer too small for `proven_deflate_all`; nothing compresses to a 20-byte gzip member.

Failure tip: inspect `codec/src/deflate.c`. The letter and line number printed name the vector; `tests/test_unit_deflate_vectors.h` is written by a private generator that runs every hand-built stream through zlib and stops if zlib's verdict is not the one written down. Not covered here: that zlib reads everything this compressor writes - a private check does that for 2,856 streams, and a private mutation run decompresses millions of damaged streams under the sanitizers; speed.

### `tests/test_unit_zstd` - Zstandard decompression

Intent: verify `zstd.h` - decompression against what libzstd made and what libzstd refuses, the window limit and the memory held, and input that is cut short, changed, or fed in pieces.

Sub-checks:

- Both builds of the block decoder (2026-11-10): the vectors and the damage sections run twice, on the build the processor gets - BMI2 on x86 where it has it - and on the plain one (`proven_zstd_decode_force_plain_`): the same verdicts and bytes from each.
- 91 streams made by libzstd 1.5.7 (by way of Node) over a corpus of seven items the test rebuilds from the same rules as the generator - nothing, one byte, a run, two bytes alternating, noise, numbered lines (Huffman literals), and 200,000 bytes of noise and copies from up to 180,000 bytes back (matches across blocks) - at levels 1, 3, 9 and 19, with and without the checksum and the content size, and the last item once more with a window of 64 KiB: each decoded in one call, a byte in and a byte out at a time (the streams under 5,000 bytes), and in steps of 7 and 13, 4,096 and 1,000, 70,000 and 65,536 bytes, to the item, whose CRC-32 and length the vector carries.
- Thirteen hand-built frames that are odd and that libzstd accepts, each with the CRC-32 and length of what libzstd makes of it - one empty raw block, an RLE block, raw, RLE and raw in one frame, content sizes of two (256 added), four and eight bytes, a window with a mantissa and a block as large, a dictionary ID of zero, a single segment of nothing, a window of exactly 8 MiB; and compressed blocks whose sequence tables are in RLE mode, so that their bits are written by hand: every kind of repeat offset, with and without literals before it, a match two back after two literals, and Huffman literals in one stream of one-bit codes - decoded whole and a byte at a time to the length libzstd gives.
- Twenty hand-built frames that are refused, each with its reason in one call and a byte at a time: not the magic number, the reserved header bit, two dictionaries (`PROVEN_ERR_UNSUPPORTED`), a 16 MiB window and a 9 MiB single segment (`PROVEN_ERR_OUT_OF_BOUNDS`), the reserved block type, raw, RLE and compressed blocks larger than the window, a content size the blocks fall short of and one they exceed, a wrong checksum on a hand-built frame and on one libzstd made, a compressed block that is only a literals header, a match from before the first byte, a sequence stream and a Huffman stream each with a bit left over, four Huffman streams for four literals - all refused by libzstd - and a compressed block of no bytes, which RFC 8878 does not allow and only libzstd's streaming decoder accepts.
- Every proper prefix of the streams under 600 bytes (over 1,500) is `PROVEN_ERR_INVALID_FORMAT`; every single-bit change of them (over 12,000) is refused or decoded within the output given, with the same verdict and the same bytes whole as in steps of 3 and 5.
- Frames in sequence, with a skippable frame between: each call stops at a frame's end with what it consumed, the next goes on without a reset, and with nothing more it stays done; bytes that begin no frame are an error on that call and every call after, until a reset; `decode_all` reads every frame; a skippable frame alone is an empty stream, no bytes are not one.
- Bounds, through an allocator that counts: a frame whose window (256 KiB) is above a 64 KiB limit is refused with only the decoder allocated; the same frame with the default limit holds at most its window and 384 KiB plus its tables, and nothing after; the same data with a 64 KiB window - longer than the window and a block, so the oldest history goes as it is decoded - decodes in steps, holding at most that window and 384 KiB; a one-byte frame costs little more than the decoder; `decode_all` one byte short is `PROVEN_ERR_OUT_OF_BOUNDS`, exactly enough is `PROVEN_OK`; a step writes nothing past what it reports; each of the first six allocations, failed in turn, is `PROVEN_ERR_NOMEM` with nothing left held.
- One call with the whole frame (v0.101.0): a 200,000-byte frame that states its size, all of it in one call's input with room for it in the output, is decoded straight into the caller's buffer as `decode_all` does - at most about 20 KiB held, no history; so is a frame made here of a 100,000-byte RLE block and a raw one. The same kind of frame split just after its first block over two calls, the first call's buffer overwritten in between, decodes right: its history stayed the decoder's. Breaks caught: lending when the frame is not all there, an RLE block counted by its size, never lending in a stream, the last block not seen as last.
- Arguments: no out pointer, a limit under 1 KiB or over 2 GiB, no allocator; null buffers with a length, missing out-parameters, no decoder; no input and no room is `PROVEN_OK` with no progress and not done; destroy and reset accept null.

- Literal sections and matches of every shape (v0.117.2), both builds: forty inputs of 256 to 40,000 bytes from alphabets of 2 to 256 symbols, made at levels 1 and 19 by this library's encoder - four Huffman streams from a few bytes long (the fast loop of `huf_four` must not start) to full ones - and runs of every period from 1 to 40 at lengths around 8, 16 and 32: each decoded into a buffer of exactly its size and in steps, to its input.

- Dictionaries (v0.104.0): four frames libzstd 1.5.7 made with a dictionary it trained on the records of `tests/test_unit_zstd_dict_vectors.h` (one record at level 3, twenty at 19, one with the dictionary's last 2,048 bytes as a raw one, one whose frame names no dictionary): each decoded in one call and a byte at a time, twice through one decoder; a frame that names a dictionary is `PROVEN_ERR_UNSUPPORTED` without one and with another set; fewer than 8 bytes is `PROVEN_ERR_INVALID_ARG`; a formatted dictionary cut anywhere in its tables or offsets, or with a repeat offset of 0 or past its content, `PROVEN_ERR_INVALID_FORMAT`; one of the content's size is taken.
- `decode_all_max`: a frame with a 16 MiB window is refused by the default limit and a byte under it, read at it; the output bound and the argument errors as `decode_all`; the encoder's own streamed frame of `window_log` 24.

Failure tip: inspect `codec/src/zstd.c`. A vector's index and letter are printed; `tests/test_unit_zstd_vectors.h` is written by a private generator that checks libzstd's verdict on every line before writing it. Not covered here: frames from other encoders than libzstd; the 130 larger streams and the 70,000 damaged ones of the private runs; speed.

### `tests/test_unit_zstd_encode` - Zstandard compression

Intent: verify the encoder of `zstd.h` - that every frame it makes decodes to its input, within the bound, the window and the memory it states, and that flushes, the end and a reset do what the header says.

Sub-checks:

- Round trips: eleven inputs the test builds - nothing, one byte, a run of 300,000, numbered lines, a million bytes of noise and copies from up to 900,000 back, random bytes, more than 128 byte values, matches at three offsets in turn (repeat offsets of every kind), two byte values and four equally common ones (Huffman weights written four bits each), and exactly 128 sequences - at levels 1 to 22 (13 to 22 on the inputs above 100,000 bytes with the 1 KiB window only: the trees are slow under the sanitizers) and windows of 1 KiB, 64 KiB and the default, with and without the checksum, in one call, and streamed at levels 1 to 4, 6, 8 and 13 - each matcher and look-ahead depth - (pieces of 7 with 64 bytes of output, 1,000 with a block flush after each and a byte of output at a time, 100,000): every frame decoded byte for byte by this library's decoder, which refuses an offset outside the window the frame states.
- A stream is the whole buffer: 300,000 bytes at every level with windows of 1 KiB and 64 KiB, streamed in pieces of 100,000 so that the input buffer slides many times, give blocks byte for byte those of the same bytes compressed whole - the hash tables, and the chain of levels 4 to 9 (rotated, being indexed by position), move with the buffer.
- The frame header: a whole buffer states its size in one, two or four bytes as a single segment, or with its window when it is larger; nothing is a 13-byte frame of one empty last block and the checksum; a stream states its window and no size. A stream with a 1 GiB window states it and decodes with a 1 GiB limit, not with the default 8 MiB; level 22, whose own window is 128 MiB, states only the size of a 5,000-byte whole buffer (v0.119.0).
- The bound: random and repeated bytes of every size to 4,096 and on to 140,000 in steps, at the nine levels: never more than `proven_zstd_encode_bound`, and one byte less room is `PROVEN_ERR_OUT_OF_BOUNDS`; the bound of the largest size is the largest size.
- Flushes and the end: 1,000 bytes without a flush give only the header; a block flush of 500 more gives blocks a decoder reads as all 1,500 bytes, the frame not over; an empty flush gives nothing; FINISH into two bytes and then the rest; input after the end is `PROVEN_ERR_INVALID_STATE`, nothing after the end is done; a reset and a new frame of 400,000 bytes; 1,000 random bytes with a block flush and then 90,000 that copy them from 1,000 back with a new `x` every 41 bytes, taken and finished in one call - the second block compressed with literals of one byte value - decoded.
- Memory, through an allocator that counts: a stream of a million bytes at each of the nineteen levels holds at most its hash tables (64 KiB to 1 MiB, 8 MiB at 10 to 19 with the default window, and 400 KiB for the optimal parse at 16 to 19), the 768 KiB input buffer, about 500 KiB for a block and the encoder, and nothing after; levels 20 to 22 streamed with a 512 KiB window hold their tables cut to it (8 MiB) and the same buffers (v0.119.0); 2,000 bytes in one call need under 64 KiB (160 KiB from level 13, which parses a short input optimally); each of the first nine allocations, failed in turn, is `PROVEN_ERR_NOMEM`, every call after says so until a reset, after which the encoder works, and nothing is left held.
- Larger tables at levels 6 to 9 (v0.103.0): a million bytes in one call holds at least the tables stated for such a buffer (3 MiB at 6, 6 MiB at 7 and 8, 8 MiB at 9) and at most that and 600 KiB, and decodes; level 5 keeps 1 MiB.
- Long-distance matching (v0.103.0): 245,760 random bytes, 554,240 more, and the first part's 240 pieces of 1,024 bytes again in another order: at level 1 with a 1 MiB window about 1,005,000 bytes without `long_distance` and under 820,000 with it, at levels 2 to 5 smaller with it than without, whole and streamed. Through a buffer that slides (window 512 KiB, 600,000 random bytes and 300,000 of their pieces from 100,000 to 480,000 bytes back): under 640,000 bytes with it, over 740,000 without. An encoder reset after another frame gives the frame a new one gives. At levels 6 and 19 the option changes no byte. Blocks full of sequences (four-byte tokens) between long matches decode. Breaks caught: larger tables not given to 6 to 9, given to streams, given to level 5; the table not moved on a slide; the option at every level; a long match extended back past the previous one (ASan); a long match's literals counted from the wrong place. Not caught, as expected: matches under 64 bytes taken, a run inside a long match hashed again, positions ahead of the current one accepted - each changes which matches are found, never what a frame decodes to; the table kept over a reset (every entry is checked against the bytes before it is used, so a stale one is passed over). Not caught: the check for sequence room before a long match is stored - reachable only when long matches less than 16 bytes apart follow a block whose sequences are all but used.
- Dictionaries (v0.104.0): the same records, one a frame and twenty a frame, at every level with the formatted dictionary and with a raw one, whole and streamed through one encoder reset between frames (1,152 frames): each decodes with the dictionary and names its ID; single records come out at most 60 % of their size without it (a third to two fifths, measured). Twenty records at level 3: the first block's literals repeat the dictionary's Huffman code (treeless). 150 bytes from the content's beginning, with a 1 KiB window, in a frame whose window is 150: a match about 8,000 bytes back - past both windows - under 40 bytes in all, decoded. A stream with a 1 KiB window, the 8 KiB dictionary and 60 KB of records: the buffer slides and the frame decodes - through a new decoder, whose buffer is the content, the window and a block, so that it moves its history over the content; a short frame after it, through that decoder, decodes: the content was copied again. A dictionary of 7 bytes, one with a repeat offset of 0 and one cut in its tables are refused.
- Blocks full of sequences (v0.102.0): 300,000 bytes of four-byte tokens from a set of 64, a random byte after each - about 26,000 sequences a 128 KiB block, which holds 16,384 - at levels 16 and 19, whole and streamed with a 64 KiB window: every frame decodes. And three-byte tokens one after another at 18 and 19, which take three-byte matches: every frame decodes. A million bytes of one value at levels 13, 16 and 19 with the largest window: under 200 bytes, in about a second under the sanitizers - before `bt_update`'s skip (found by the private encoder check), putting every position of such a run into the trees took minutes.
- A block that is all literals to its end: 128 KiB, streamed at levels 16 to 22, whose only match is its last nine bytes and costs more than they do; it decodes, and under UBSan nothing is read past the prices of the literal lengths.
- Pinned output: the size and CRC-32 of twenty whole frames (at levels 1 to 3, 6, 9 to 19 and 22 - 22 on the 1,000,000-byte input -, and 13 on a 50,000-byte input, parsed optimally) and of eight streamed at levels 3, 4, 6, 8, 13, 16 and 19 with a sliding 64 KiB buffer, each by an encoder that made a frame of the same input before - frames libzstd decoded when they were pinned. Binary-tree breaks (levels 13 to 15) caught: the trees rotated as a chain when the buffer slides, the positions skipped by a match left out of the trees, the walk not stopped at the input's end (an out-of-bounds read). Not caught, as expected: the trees' order mirrored (insert and search compare the same way - an equivalent tree), and a node older than the trees' reach followed (only when the trees hold fewer positions than the window, above 2 MiB of input at the largest window; it changes which matches are found, not whether they are right). Optimal-parse breaks (16 to 19) caught: positions already in the trees put in again (corrupt frames), the match the path stopped at not written, repeat codes priced without the shift a sequence with no literals makes, a literal's length priced once, short inputs not parsed optimally from 13, the three-byte table not moved on a slide; a stretch not held to the sequences left - also when held for four-byte matches at 18 and 19 - and the loop not stopped for them (each an overflow of the sequence buffer, found by ASan on the blocks full of sequences). Not caught here: the path's stack sized for four-byte matches - no unit-test input fills a stretch with three-byte matches alone; the private encoder check met it on a real file under UBSan (1,027 matches in one stretch) before the bound was one match per three bytes. Not caught, as expected: three-byte matches taken from any distance (priced, and rarely chosen: the limit saves work).
- Arguments: no out pointer, no options, no allocator, a level outside 0 to 22, a window outside 10 to 30; null buffers with a length, missing out-parameters, an unknown flush, no encoder; no input and no room is `PROVEN_OK` with no progress; destroy and reset accept null.

Failure tip: inspect `codec/src/zstd_encode.c`. A failing input is printed with its level and window. A changed pin means changed output: if that was meant, the private check (`docs/checks/zstd-encode`) decodes the new frames with libzstd before they are pinned again. Not covered here: that libzstd decodes everything the encoder makes - the private check does that for 5,815 frames, and 1,620 with long-distance matching, under the sanitizers; speed.

### `tests/test_unit_brotli` - Brotli decompression

Intent: verify `brotli.h` - decompression against what libbrotli made and what libbrotli refuses, the window limit and the memory held, and input that is cut short, changed, or fed in pieces.

Sub-checks:

- Both builds of the block decoder (2026-11-10): the vectors and the damage sections run twice, on the build the processor gets - BMI2 on x86 where it has it - and on the plain one (`proven_brotli_decode_force_plain_`): the same verdicts and bytes from each.
- 110 streams made by libbrotli 1.1.0 (by way of Python's brotli) from ten inputs - 5,000 bytes of an HTML page and of C, mixed scripts in UTF-8, dictionary words, random bytes, signed 16-bit integers, a run of 20,000, one byte, nothing, and HTML, numbers and Korean text in one (at qualities 10 and 11, which switch literal block types for it) - at qualities 0, 1, 5, 9 and 11 and windows of 1 KiB (shorter than most inputs) to 16 MiB, in text and generic modes: each decoded in one call, a byte in and a byte out at a time (the streams under 5,000 bytes), and in steps of 7 and 13, 4,096 and 1,000, 70,000 and 65,536 bytes, to the input, whose CRC-32 and length the vector carries.
- 66 hand-built streams that libbrotli decodes, each with the CRC-32 and length of what it makes of them: metadata blocks (of 0, 7 and 300 bytes, and as the last meta-block), uncompressed meta-blocks, a stream of nothing, every window size from 10 to 24 bits, a dictionary word under each of the 121 transforms, words of every length with the first and last index and the first and last transform, capitals of words that begin with two- and three-byte letters, a word as the first bytes of a stream and in a 1 KiB window, the four context modes, context maps with runs of zeros (up to 16 run codes) and move-to-front, 64 literal codes, a distance context map, all 16 short distance codes, the implicit last distance and a dictionary word reached by it, distance codes with every postfix size and three direct-code counts, inserts and copies with the longest extra bits, block switches in each category (to the type before, to the next, by number - in the middle of a command too, from a block of one literal code to one of several), a literal code of 15-bit codes read four in a row, prefix codes simple (one to four symbols, both shapes of four) and complex (two symbols, runs of 16 and 17, the first two or three lengths skipped, and a code whose code-length code has one symbol) - decoded whole and a byte at a time.
- 25 hand-built streams libbrotli refuses, refused whole and a byte at a time (bytes after the end are left unconsumed by the step and refused by `decode_all`): the reserved window pattern, a metadata block's reserved bit, its length's last byte zero and its padding not zero, a length's last nibble zero, an uncompressed block's padding, the end's padding, a byte and a second stream after the end, a simple code with a symbol twice and one past its alphabet, a code-length code over- and under-subscribed, a code under- and over-subscribed, a run past the alphabet, a context-map run past the map, an insert and a copy past the meta-block, a short distance code of zero and below, dictionary references of length 3 and 25, transform 121, and a word longer than what is left.
- Every proper prefix of the streams up to 400 bytes (9,047) is `PROVEN_ERR_INVALID_FORMAT`; every single-bit change of them (72,376) is refused or decoded within the output given, with the same verdict and the same bytes whole as in steps of 3 and 5.
- The end of a stream: a step decodes a stream with five bytes after it and stops at its end, consuming the stream alone; after the end it takes nothing; a reset reads the next stream; a window field that RFC 7932 does not allow is an error on that call and the next; no bytes are not a stream.
- Bounds, through an allocator that counts: a stream with a 16 MiB window is refused by a 64 KiB limit with only the decoder allocated; with the default limit 5,000 bytes of it hold under 64 KiB, not the window; a stream five times longer than its 1 KiB window decodes in steps, the history going round; one byte costs little more than the decoder; `decode_all` one byte short is `PROVEN_ERR_OUT_OF_BOUNDS`, exactly enough is `PROVEN_OK`; a step writes nothing past what it reports; each of the first six allocations, failed in turn, is `PROVEN_ERR_NOMEM` with nothing left held.
- The fast path's distance table (v0.101.0, made once a meta-block): breaks caught by the streams above - a direct distance off by one, a distance's extra bits one short, the table not remade for a later meta-block, and the last two bytes not read for a command of one literal.
- Arguments: no out pointer, a limit under 1 KiB or over 2 GiB, no allocator; null buffers with a length, missing out-parameters, no decoder; no input and no room is `PROVEN_OK` with no progress and not done; destroy and reset accept null.

The suite is a skip in a build with `PROVEN_NO_BROTLI`.

Failure tip: inspect `codec/src/brotli.c`. A vector's name is printed; `tests/test_unit_brotli_vectors.h` is written by a private generator that checks libbrotli's verdict on every line before writing it. Not covered here: the 502 larger streams of the private run (Python's and Node's libbrotli), the 1,437,490 damaged copies compared with libbrotli, the largest code tables; speed.

### `tests/test_unit_hmac` - SHA-384, SHA-512, HMAC and HKDF

Intent: verify the SHA-2 digests added for TLS, HMAC and HKDF against the documents that define them, and the two memory calls that handling a secret needs.

Sub-checks:

- SHA-512 and SHA-384 of `abc`, the empty message, the 896-bit message and a million `a` fed in a thousand pieces: the values of FIPS 180-4.
- Twenty-two lengths from 0 to 1000 on each side of the padding boundary (111, 112, 113) and the block boundary (127, 128, 129, and their multiples), both digests at each; every split of 300 bytes into two updates, and a byte at a time with empty updates among them, give the one-shot digest.
- HMAC: RFC 4231 test cases 1, 2, 3, 4, 6 and 7, an empty key with an empty message, and keys of exactly one block and one byte more, for SHA-256, SHA-384 and SHA-512 - one-shot and streamed a byte at a time, with nothing written past the MAC's own size. An unknown hash and a null key are `PROVEN_ERR_INVALID_ARG` with nothing written; a state that was not begun ignores update and final; after final every byte of the state is zero.
- HKDF: RFC 5869 A.1, A.2 and A.3 (extract's pseudorandom key and expand's output), the A.1 inputs over SHA-384 and SHA-512, 200 bytes, 1 byte, and exactly one block and one byte more - extract, expand and the combined call, writing exactly the length asked. Different `info` gives different keys. 255 blocks succeed; one byte more is `PROVEN_ERR_OUT_OF_BOUNDS` with nothing written; a short key, an unknown hash and a null input are `PROVEN_ERR_INVALID_ARG`.
- `proven_mem_equal_ct`: equal ranges, a flip of each of 512 bits, different lengths, empty and null ranges. `proven_mem_wipe`: zeroes exactly the bytes named - one range inside a pattern, then 1,040 ranges (sixteen alignments by lengths 0 to 64) each with a guard on both sides, then 5,000 bytes; a null or empty range is left alone.

Failure tip: inspect the SHA-512 section of `src/proven/hash.c`, `crypto/src/hmac.c` and the end of `src/proven/memory.c`. The digests at boundary lengths and the HKDF values over SHA-384 and SHA-512 are not printed by any standard: they were computed with Python's `hashlib` and `hmac` by a script that first reproduced the published vectors. That `proven_mem_equal_ct` takes the same time whatever it finds, and that `proven_mem_wipe` survives optimisation, are properties of the source and are not observed by this test.

### `tests/test_unit_aes_rng` - an AES-256-CTR random generator

Intent: verify `proven_aes_rng_t` (`aes.h`, v0.117.0, RFC-0049) against OpenSSL and an independent model, and that it keeps the ChaCha generator's rules.

Sub-checks:

- The standard: an independent model (one block at a time through `proven_aes_encrypt_block`) gives OpenSSL's `aes-256-ctr` bytes 0..63 and 976..991 for the key 00..1f and a zero IV; the generator's first 64 bytes are OpenSSL's; the erasure model's first 992 bytes are plain AES-256-CTR, the next are not.
- Key erasure: 40 KiB equal the model drawn in one fill, in pieces of fourteen sizes from 1 to 4,096 bytes, and as words; `PROVEN_AES_RNG_NO_ERASURE` is plain AES-256-CTR; a seed of one's own ignores the options for a seed from entropy; 13 bytes handed out are zero in `block`.
- The plain stream across the 32-bit counter's wrap: eight blocks from 2^32 - 2 are the model's, and the counter is past the wrap.
- The processor's AES instructions and the bitsliced cipher (forced) give the same 10,000 bytes, and the model's.
- Seeding from entropy: with `PROVEN_AES_RNG_RESEED_EVERY_MIB` two copies agree for 1,024 epochs and part right after; without it they never part; a zeroed generator gives zeros, 0 and an invalid trait; `proven_rng_range` through the trait stays in range; `proven_random_fork_generation` is steady in one process.
- Fork (POSIX): parent and child draw 64 bytes after a word - different when seeded from entropy, the same with `PROVEN_AES_RNG_NO_FORK_RESEED` and with a seed of one's own. Switching the fork check off fails this section.

Failure tip: inspect the `proven_aes_rng_` functions at the end of `crypto/src/aes.c` and `proven_crypto_aes_ctr` in `crypto/src/crypto_aes.c`; the hardware path is `crypto/platform/proven_sys_aes.c`. A mismatch with OpenSSL in the first 64 bytes is the cipher; with the model only past byte 992, `aes_rng_blocks` or `aes_rng_rekey_with`.

### `tests/test_unit_crypto` - the cryptographic primitives under TLS

Intent: verify the internal primitives the TLS unit will stand on against another implementation, and that each refuses what it must. They are not public API; the test reaches them through `crypto/src/proven_internal_crypto.h`.

Sub-checks:

- ChaCha20-Poly1305: the example of RFC 8439 section 2.8.2 and fifteen more at lengths on each side of the 16- and 64-byte boundaries; sealing, opening, and a changed tag or associated data refused with the output zeroed.
- AES-GCM: the blocks of FIPS 197 appendix C, twenty more blocks, and thirty-two messages for 128- and 256-bit keys - run on the bitsliced code (forced by a test hook), run again on the processor's AES and carry-less multiply where it has them, sealing in place, and a changed tag, text or associated data refused. Then the two implementations against each other on twenty-four further messages. A key of another size is refused.
- The key schedule on the processor (AESKEYGENASSIST, x86; RFC-0025 step 3): the round keys and the GHASH key of 200 keys of 16 bytes and 200 of 32, byte for byte against the portable schedule.
- AES-GCM on the hardware path, which takes eight blocks at a time: against the bitsliced code on every length from 0 to 1,100 bytes with associated data of 0 to 400 bytes at sixteen alignments and both key sizes - sealed, sealed in place, opened, and each side opening the other's - and on four records of the largest TLS size; the counter mode alone against the bitsliced block cipher at 28 starting counters around each place a byte of the counter carries (2^8, 2^16, 2^24, 2^32), so that every carry falls inside a run of eight. A 32-bit x86 build runs the same cases through its four-block code; `-DPROVEN_SYS_AES_WIDE=4` builds that code on a 64-bit machine.
- AES-GCM in one pass (x86): that a hardware context takes it and a portable one does not; against the bitsliced code on every length from 0 to 2,048 bytes and on associated data of every length from 0 to 64 bytes (at eleven lengths of text around the group and block edges), both key sizes, at seven alignments - sealed, sealed in place, opened in place, and opened by the bitsliced code; for each, a changed tag refused with every byte of the output cleared and the byte after it untouched, and a changed byte of ciphertext refused.
- Multi-precision arithmetic: Montgomery multiplication, modular addition and subtraction, exponentiation, inversion modulo a prime, and reduction of a wide value, for the field and order of P-256 and P-384, the order of Curve25519 and odd moduli from 33 to 2049 bits, with 0, 1 and n-1 as operands; the comparisons; an even modulus, 1 and 0 refused. For each modulus, that the low limb of the modulus times the inverse kept for it is -1 in a limb, and that preparing it as a secret modulus gives the same numbers (and again for over 500 moduli with the top bit set, made of words that lead the public way's long division to its corrections); at ninety-five moduli of all-ones bytes from one byte to 1,024, identities the arithmetic must satisfy without an oracle (the square of n-1, a product in both orders, a plain product reduced, a power two ways, the remainder by a small divisor against the general reduction); and the exact division by a small number. The suite passes with 64-bit limbs and, built with `-DPROVEN_CRYPTO_MP_LIMB_BITS=32`, with 32-bit ones.
- P-256 and P-384: public keys and ECDH shared secrets; ECDSA with the deterministic nonce of RFC 6979 - its appendix A.2.5 example first - over SHA-256, SHA-384 and SHA-512, and verification of the same in raw and in DER form; a changed digest or signature, a DER signature one byte long or short, a point off the curve, a compressed point, a scalar of 0 or of the group order, and r or s of zero are refused. Each curve's constants against what the general code computes from its prime and order, and its table of the generator, entry by entry, against sums by the complete formulas. k P by signed windows against doubling and adding a bit at a time, and k G by the table's signed combs against the windows, for 540 scalars - 0 to 39, n - 1 to n - 39 (the walk's last addition doubles for n - 34 on P-256 and n - 38 on P-384), powers of two and one less at the edges of the combs' teeth, and forty a curve from a fixed stream, some with runs of zeros or ones. The product, square and inverse modulo P-256's order against the general code for 844 pairs. The suite passes with each table `PROVEN_CRYPTO_P256_TABLE` chooses (`_LARGE`, `_MEDIUM`, `_SMALL`); a run has the one its build chose and prints its size. Verification's variable-time walk: its additions against the complete formulas where the formulas it uses are wrong and branch instead - P + P, P + (-P), the point at infinity on either side - and P + 2P, for P = G, -G and six random multiples a curve; then k1 G + k2 Q against the constant-time code for 40 pairs a curve - Q = G with k1 = k2, with k1 = n - k2 (the sum is the point at infinity) and with either or both zero, Q = -G with k1 = k2, random points with long runs of ones and of zeros in a scalar, and random scalars.
- P-256's own field against the general code (v0.90.0): public keys, shared secrets, deterministic signatures and verifications for 40 scalars (1, 2, n - 1, n - 2, nearly all ones, random) the same bytes and verdicts from both; a point off the curve refused by both. Its reduction alone (v0.101.0, the field on named words): values t = U 2^256 - m p made so that the reduction meets U just below p, at p, and above it with words that make the final subtraction borrow across p's second word - odds of 2^-32 from random values - each agreeing with the general code's t / 2^256 mod p (441 made values; none where the build has no field of P-256's own). Breaks caught: twelve, one at each carry and borrow of the product, the square, the reduction and its final subtraction; two of them only by the made values. Its addition and subtraction alone (2026-11-10, the field's sum and difference on named words): every pair of twelve values below p - 0, 1, 2, p - 1, p - 2, 2^256 - p - 1, 2^256 - p, (p - 1) / 2 and words of all ones or zeros - and each value with p minus itself, so that sums of exactly p, just above it, at 2^256 - 1 and past 2^256 are met, each sum and difference the general code's (155 pairs). Breaks caught: nine, at each carry and borrow of both and at the sum's choice between r and r - p; the choice without its no-borrow case (a sum of p left unreduced) only by these pairs. The product's and the reduction's form for GCC (2026-11-10, carries as comparisons of 64-bit words; Clang keeps the 128-bit form): nine breaks caught, one at each carry of the product and of a reduction step, under GCC 14.
- X25519 and Ed25519: the examples of RFC 7748 section 6.1 and RFC 8032 section 7.1 first, then twenty more of each; a point of small order is refused by the key exchange; a changed R, S, public key or message, and the signature with the group order added to S, are refused. The iterated exchange of RFC 7748 section 5.2 after one round and after a thousand; a coordinate of p or more and one with the 256th bit set give what the number they are modulo p gives; forty-eight pairs of keys from a fixed stream, the extreme scalars among them, agree on their secret, and each key's signature verifies under it alone. The base point's table, entry by entry, against the general multiplication; k B by the table's signed comb against the general walk for 40 scalars - 0, 1, 16, L - 1, L - 2, the edges of each tooth and random ones; and verification's variable-time s B + k Q against the constant-time code for 40 pairs - Q = B and Q = -B with s = k (the latter's sum the identity), either or both scalars zero, k = L - 1, random points with long runs in k. With 64-bit limbs the field is five limbs of 51 bits; built with `-DPROVEN_CRYPTO_MP_LIMB_BITS=32` it is ten of 26 and 25, and the same checks pass.
- RSA verification: PKCS #1 v1.5 and PSS over three hashes and moduli of 2048, 2049, 2056 and 3072 bits, with public exponents 65537 and 3 and salts of the hash length, 0 and 20; a 1024-bit key, a changed digest or signature, another hash, another salt length, a PSS signature offered as PKCS #1 and the reverse, a short signature, and a signature equal to the modulus are refused.
- AES-GCM with two blocks to a register (VAES, x86-64), against the form with one, each opening what the other sealed: every length from 0 to 2,048 bytes, 51 lengths about 16 KiB, and one message over 1 MiB, where the counter carries past its low sixteen bits. Where the processor has no VAES the one form is all there is, and the line says so.
- SHA-256 on the processor's instructions (x86, AArch64) and on the portable code: 561 lengths from 0 to 4,160 bytes at 33 alignments, whole and in two pieces; the block function over a chain of 143 blocks from a state of nearly all ones; the digest of "abc" on both.
- Breaks caught (each run once): in the wide AES-GCM, the second fold started a round late, the counters stepped by three, the last group folded from a wrong offset, two bytes of the counter exchanged, and the counter handed on cut to sixteen bits; in SHA-256, the schedule's W[t-7] taken a word off, and the last block's sum left out.
- The assembly of P-256 and Curve25519 (x86-64 with BMI2 and ADX) against the C code: 6,000 sets of numbers made of the words at which carries happen - products, squares, the two point additions and three doublings, on coordinates on the curve or not, the same point twice among them; then 40 public keys, shared secrets, signatures and verifications with and without it, RFC 7748's thousand rounds with and without it, and coordinates of p or more. Where the build or the processor has no assembly, the line says so.
- The Montgomery product and square in assembly (x86-64 with BMI2 and ADX) and on the portable loops, 1,062 cases over moduli of 120 to 1,024 bytes, random and all ones, with the output over an input, and 18 powers with a secret exponent over moduli of 1,024, 1,536 and 2,048 bits. Lengths that are not whole blocks of 64 bytes take the portable loops both times.

Failure tip: inspect the `src/proven/crypto_*.c` file the failing section names, and `crypto/platform/proven_sys_aes.c` for the hardware path. The expected values are in `tests/test_unit_crypto_vectors.h`, written by a private generator from Python `cryptography`; where a standard prints the value, the generator reproduced it first. Not covered here: constant-time behaviour (a private Valgrind check), and the larger adversarial vector sets (a private Project Wycheproof run). That the variable-time functions are reached from verification alone is not a test here but a build step: `scripts/check-vartime.py`, run by `./nob build`.

### `tests/test_unit_cert` - X.509 certificates

Intent: verify that certificates are read strictly, matched against names by the stated rules, and that a chain is accepted or refused exactly as another implementation built it to be.

Sub-checks:

- Reading: the fields of a leaf, an RSA root and an intermediate (version, key kind and bytes, signature kind and hash, validity as Unix seconds, CA flag, path length, key usage, extended key usage, alternative names), every view inside the caller's bytes; every proper prefix of a certificate refused; a sweep of single-bit changes over the whole certificate with no read outside the buffer; a trailing byte, a non-minimal length and an indefinite length refused.
- Names: the DNS names, a wildcard for exactly one label, IPv4 and IPv6 literals in two spellings; a prefix, a suffix, a subdomain, an empty label, two labels under a wildcard, another address, an octet with a leading zero and the subject's common name refused. The public-key pin equals SHA-256 of the SubjectPublicKeyInfo.
- PEM: blocks found among other text, labels returned, a short buffer reported with the size needed and the position unmoved; a missing END line, another END label, a bad symbol, an impossible length, misplaced padding and stray bits refused.
- The store: a bundle taken entry by entry with a non-certificate block skipped, growth past its first capacity, copies that outlive the caller's bytes, text with no certificate and bytes that are not one refused without changing it.
- Chain verification, fifty cases with the error code, the fault and the depth each must give: RSA, P-256, P-384 and Ed25519 keys with PKCS #1, PSS and ECDSA signatures; an intermediate or the leaf as the anchor; extra certificates in any order; the name rules again; before and after the validity period; an expired and a not-yet-valid leaf; a missing intermediate; an anchor with the right name and another key; one changed signature bit; an issuer that is not a CA, or whose key usage does not allow issuing; a path length exceeded; name constraints permitting, excluding, by address, and against a wildcard; an unknown critical extension; the wrong extended key usage in each direction; a hash that is not accepted; a name only in the common name; a version 3 anchor that is not a CA; a trailing byte; two CAs that issued each other with no anchor above them (the search ends, no issuer); nine certificates below the anchor (accepted), and ten and eleven (too deep: `PROVEN_CERT_MAX_DEPTH` counts the anchor); an intermediate with a 1,024-bit RSA key (refused; the fault named is a bad signature, RFC-0068 A-13), and a leaf with one (accepted: the leaf's key is checked where it is used, in a CertificateVerify); SHA-1 with RSA; IDNA A-labels in another case and under a wildcard matched, and a U-label host refused.

Failure tip: inspect `crypto/src/cert.c`. The chains are in `tests/test_unit_cert_vectors.h`, written by a private generator with Python `cryptography`; their dates are fixed and the test supplies the time. The case's text says what was built. The SHA-1 certificate is made by changing a SHA-256 one's algorithm identifiers and signing its TBS again (the generator's library will not sign one with SHA-1). Not covered: the Windows root store beyond being opened by the manual example.

### `tests/test_unit_tls_keys` - TLS 1.3 key schedule and records against RFC 8448

Intent: verify the parts of TLS 1.3 below the state machine - the transcript hash, the key schedule, record protection - against the published example handshakes, value by value. Internal code, reached through `net/src/proven_internal_tls.h`.

Sub-checks:

- RFC 8448 section 3 (a simple 1-RTT handshake) replayed in the RFC's order with the test's own transcript: the early, handshake and master extractions; every `Derive-Secret`, with its context required to equal the transcript hash at that point; both Finished values; the resumption secret; each traffic key and IV; and each protected record sealed to the printed bytes, opened again, refused with one bit changed and refused under the next sequence number.
- Section 4 (resumption): the pre-shared key as the early secret, the binder over the truncated ClientHello, the early traffic secrets, EndOfEarlyData in the transcript.
- Section 5 (HelloRetryRequest): the first ClientHello replaced in the transcript by a `message_hash` message. Section 6 (client authentication): the client's Certificate and CertificateVerify before its Finished. Section 7 (compatibility mode): ChangeCipherSpec records outside the transcript.
- The exporter's two expansions (v0.133.0): from section 3's exporter master secret, three answers computed outside the library (Python's `hmac` and `hashlib`): RFC 9266's label with no context and 32 bytes, a label and a context with 64 bytes (two blocks), and a label of 249 bytes.
- Beyond the traces: `TLS_AES_256_GCM_SHA384` and `TLS_CHACHA20_POLY1305_SHA256` seal and open records from empty to 2^14 bytes; padding is stripped; a record of only zeros opens with type 0 (which the engine refuses with unexpected_message); a body shorter than a tag and a type, one over the limit, and an inner plaintext over 2^14 + 1 bytes with its padding are refused, one of exactly 2^14 + 1 taken.

Failure tip: inspect `net/src/tls_keys.c`. The step letter printed on failure names the operation (the test's header comment lists them). `tests/test_unit_tls_vectors.h` is written by a private generator from the RFC's text. Not covered: the traces are all `TLS_AES_128_GCM_SHA256`, so no published value checks the SHA-384 schedule; and this is not a handshake - no state machine is exercised.

### `tests/test_unit_quic_crypto` - QUIC packet protection and transport parameters

Intent: verify QUIC versions 1 and 2 below the transport (RFC-0017 Q-1, RFC-0036) - variable-length integers, packet numbers, packet protection, the Retry integrity tag and the transport parameters - against the published examples, byte for byte, and refuse every change. Internal code, reached through `net/src/proven_internal_quic.h`.

Sub-checks:

- RFC 9000 appendix A.1: the four variable-length integers decode (and 37 in two bytes), one byte short is refused, the writer uses the shortest form; the first and last value of each length round-trip at that length and 2^62 has none. Appendix A.3: the packet number example, the first packet, both directions of a wrap, the half-open window, and no candidate above 2^62.
- RFC 9001 appendix A.1: the initial secret from the version 1 salt and the 8-byte connection ID, both sides' secrets, the labels `quic key` and `quic hp`, and each side's key, IV and header protection key.
- Appendix A.2 and A.3: the client's 1,200-byte Initial (a CRYPTO frame padded to 1,162 bytes, packet number 2 in four bytes) and the server's (packet number 1 in two) protected to the printed bytes, each mask as printed, and opened again to the same number and payload; the client's keys do not open the server's packet.
- Appendix A.4: the Retry tag as printed; every bit change of the packet or of the connection ID, and every truncation, fails the check.
- Appendix A.5: ChaCha20-Poly1305 - key, IV, header protection key, the next key phase's secret (`quic ku`), the mask with the counter taken little endian, and the 21-byte short-header packet; packets too short to sample are not protected.
- Every single-bit change and every truncation of the three protected packets (12,204 in all) fails to open; a long header's top four bits and a short header's top three are never masked, over 64 packet numbers whose masks would change them; `TLS_AES_256_GCM_SHA384` protects with AES-256 for both keys.
- Transport parameters: those of RFC 9001's own ClientHello decode to the values it carries and the defaults for the rest, and are refused as a server's (no `original_destination_connection_id`); every parameter a server sends round-trips, a zero-length connection ID included; every buffer too small is refused; a client never sends what only a server may; a parameter at its default is left out and every prefix of a list is refused; each range limit (`max_udp_payload_size` 1,200 to 65,527, `ack_delay_exponent` to 20, `max_ack_delay` below 2^14, `active_connection_id_limit` from 2, stream counts to 2^60) is refused one past it and accepted at it; repeated, malformed, missing, server-only and oversized parameters are refused; unknown and reserved ones are skipped; a server's `preferred_address` is read and refused with a zero-length connection ID, cut short, or from a client, and is never sent.

The suite is a skip in a build with `PROVEN_NO_HTTP3`.
- QUIC version 2 (RFC 9369 appendix A; RFC-0036): the Initial secrets from version 2's salt, each side's key, IV and header protection key under the "quicv2" labels, the client's and the server's Initial protected as printed, the Retry's tag under version 2's key and nonce (chosen by the packet's Version field), the ChaCha20 short header packet and "quicv2 ku"; version 2's header types written and read; every change of the two Initials refused, and version 1's keys do not make version 2's packet.
- version_information (RFC 9368 section 3): read from a client and a server (a server's list may be empty), written and read back; refused with TRANSPORT_PARAMETER_ERROR when not a whole number of versions, a version is zero, more than eight are listed, or a client's chosen version is missing from its list.

Failure tip: inspect `net/src/quic_crypto.c`. `tests/test_unit_quic_vectors.h` and `tests/test_unit_quic_vectors_v2.h` are the RFCs' text, written by a private generator. Not covered here: a real peer - the private check drives aioquic's TLS engine against this library's in QUIC mode; the connection that uses these packets (`tests/test_unit_quic_conn`).

### `tests/test_unit_quic_frame` - QUIC packet headers and frames

Intent: verify the reading and writing of RFC 9000's packet headers and frames (RFC-0017 Q-2) - the codec under the connection. Internal code, reached through `net/src/proven_internal_quic.h`.

Sub-checks:

- The headers of RFC 9001 appendix A's packets located: the client's Initial (version 1, its connection IDs, no token, the packet number at byte 18, 1,200 bytes), the server's, two coalesced packets one after the other by their Length, the Retry's token between the connection IDs and the tag, and the short header with a zero-length connection ID. The client's and server's Initial headers and the short header written to the RFC's bytes; the Retry built to the RFC's bytes with its tag, and not built into too little room; a Length past two bytes, a Retry and a five-byte packet number not written; a Handshake header read back.
- Headers refused: the Initial cut at each of its first twenty bytes, a Length one byte past the datagram, the fixed bit clear, a 21-byte connection ID, a Retry with no token, a short header shorter than this side's connection ID or with the fixed bit clear.
- Version negotiation built (listing version 1) and read, a list that is not whole or is empty refused; a long header of another version located by its invariants alone.
- Packet number lengths: RFC 9000 appendix A.2's two examples, the boundaries with nothing acknowledged, and, over 3,000 by 70 cases, every length written decoding again to the same number.
- Every frame type of version 1 (23 shapes) written and read back the same, every prefix of each refused with FRAME_ENCODING_ERROR, and nothing written into one byte too little room; a STREAM frame without a length runs to the end of the packet; the frames allowed in Initial and Handshake packets, the ack-eliciting and the probing ones.
- ACK ranges written highest first and walked back the same, as many as fit when room is short; a first range, a gap and a range below zero refused, a range ending at zero taken, ECN counts read, a count past the frame refused.
- Malformed frames with their codes: a frame type in a longer encoding (PROTOCOL_VIOLATION); an unknown type, DATAGRAM included; STREAM and CRYPTO past 2^62 - 1; an empty NEW_TOKEN; MAX_STREAMS and STREAMS_BLOCKED above 2^60; NEW_CONNECTION_ID with no connection ID, with 21 bytes, or retiring above its own number; PATH_CHALLENGE with seven bytes; a CONNECTION_CLOSE reason past the packet. Writing a short PATH_CHALLENGE, an ACK through the general writer or an unknown type writes nothing.

The suite is a skip in a build with `PROVEN_NO_HTTP3`.
- Version negotiation lists versions 1 and 2 (RFC-0036).

Failure tip: inspect `net/src/quic_frame.c`.

### `tests/test_unit_quic_conn` - QUIC connections

Intent: verify the QUIC connection (RFC 9000, RFC 9002; RFC-0017 Q-2): no socket and no clock of its own, so two engines run over this test's simulated network - a virtual clock, and a seeded network that delays, loses, duplicates and reorders datagrams and can capture them all. Internal code, reached through `net/src/proven_internal_quic.h`.

Sub-checks:

- The handshake completes and the client confirms it, and without a Retry the server counts the client's address as validated once a Handshake packet arrived (RFC 9000 section 8.1); one stream each way carries a megabyte, every byte checked against a pattern of its stream and offset.
- At 1, 5 and 20 percent loss, with reordering and duplication and jitter: four streams, half a megabyte each, both ways, every byte in order.
- A lost Finished behind 1-RTT data: the client's two first datagrams that carry a Handshake packet (its Finished, then the probe that carries it again) are lost while it is already sending a megabyte the server cannot read yet; the Finished goes out again although that data fills the congestion window, and the megabyte arrives. Before this was fixed, the client waited for an acknowledgement that could not come, with no timer left (found by the private UDP check, once in seventeen runs).
- A hundred bidirectional streams from the client and a hundred unidirectional ones from the server at once; the 101st of each kind is PROVEN_ERR_BUSY; once they end, both sides have freed every stream, and a hundred more open on the credit MAX_STREAMS renews.
- A server that requires a Retry: a Retry for each datagram of the ClientHello (two, with the default groups), the token comes back, the address counts as validated, and data flows.
- A ClientHello in two datagrams (RFC-0084: X25519MLKEM768's share alone is 1,216 bytes): as sent, the second first, the first lost, the second lost, both twice, each with and without a Retry - the handshake completes and data flows both ways; with the classical groups it is one datagram and one Retry; a client that sends X25519 first is brought to the hybrid by a HelloRetryRequest over QUIC.
- Version negotiation: a client Initial of another version is answered; a client ignores an answer that lists version 1 and goes on; one that does not ends the attempt (CONNECTION_REFUSED).
- An application's close (0x1234) reaches the peer as the peer's, application, with its code; both sides end after the closing period; the draining side sends nothing. A close asked for two seconds after the engine last saw the clock, its timeout looked at before anything is sent, is not over at once: the closing period starts at the first chance to send the close, and the peer gets its code. (Before this was fixed the period began at the stale time and the close was never sent; found when the event server closed an idle connection.) Both sides closing at once, the peer's close arriving before this side's own has gone: over within a second, a draining period, not the idle timeout.
- Acknowledgements alone (RFC 9000 section 13.2.1): an idle connection between two of these engines sends no datagram in a second. Before this was fixed each side answered the other's ACK-only packet with one of its own, a hundred datagrams a second here (found by the event server's test, where both ends are this library; aioquic never answers an ACK, so the interop check could not see it).
- Eighteen frames that break RFC 9000's rules, read by a server: STREAM on its own unidirectional stream, on a server stream not opened, past the stream limit, past the stream's window, past a final size; RESET_STREAM below what was received; STOP_SENDING, MAX_STREAM_DATA and STREAM_DATA_BLOCKED on a stream of the wrong direction; HANDSHAKE_DONE and NEW_TOKEN to a server; RETIRE_CONNECTION_ID of one never issued; an ACK of a packet never sent; an unknown frame; CRYPTO past its window; a connection ID past the limit and two IDs for one sequence number; five streams' offsets past the connection's window. Each closes with the code RFC 9000 names, and the client is told it. MAX_DATA in an Initial packet is PROTOCOL_VIOLATION.
- The idle timeout: on a silent network neither side closes before 30 seconds, and both have closed silently by 35; with a server that says 2 seconds, the client is open after 1.5 seconds of silence and both have closed by 4 - the lesser of the two.
- A stateless reset from a server that lost its state ends the client.
- The amplification limit: a server whose client is heard once sends at most 3,600 bytes for its 1,200; when the client is heard again the handshake completes. Such a server, closed by its application while it owes that address nothing more, can send no close and still ends within five seconds, its closing period - not at the idle timeout - having sent no more than three times what it received (before this was fixed it was held for the idle timeout: found by the event server's flood check). An Initial in a 70-byte datagram, made by the test from the connection ID as anyone can, is dropped by the server; the same packet in a 1,200-byte datagram is read (RFC 9000 section 14.1).
- A client whose address changes mid-transfer (a NAT rebinding): the server starts validating the new path, a PATH_RESPONSE that does not echo its challenge validates nothing, the right one does, the server sends there, and the transfer completes. The same change with the server's PATH_CHALLENGE lost (everything that reaches the client for three one-way delays after the server sees the new address): the packet is declared lost and the challenge goes again (RFC 9000 section 8.2.1), so the path is validated in one validation (`path_validations` 1), not given up at the validation timer and begun again (2).
- Key updates started by the client and then by the server in the middle of a transfer: the other follows, nothing is lost, two updates on each side. With the threshold set to 300 packets, each side updates by itself (RFC 9001 section 6.6) - at least five times each over two megabytes each way at 2 percent loss - and nothing is lost; with an update due every 4 packets, faster than a round trip, every byte still arrives, no packet is undecryptable, and neither side updates more often than once a round trip - not again before a packet under its current key is acknowledged.
- The path's datagram size (RFC-0018 S-2, PMTU probing, RFC 9000 section 14.3): on a path that carries 1,452 bytes both sides reach it with one probe each, none lost, and an idle connection then sends nothing in five seconds; a megabyte goes at that size. When the path then stops carrying more than 1,280 bytes, the next megabyte still arrives and the sender has fallen back and found a size the path carries. On a path that never carried more than 1,280, each side settles within 32 bytes below it (1,263), its lost probes counted as no packet loss and leaving the congestion window as it was, and a megabyte each way loses no packet. Thirty seconds in which nothing reaches the server (a 120-second idle timeout): the probe timeouts send the size back, the probes lost meanwhile are not counted against any size, and once the path is back the size is 1,452 again. A path narrowed toward the server only, the client writing 3,000 bytes a turn: the stream arrives whole, the client falls back to a size the path carries, the server keeps 1,452. A narrow path that widens (v0.100.0, RFC 8899 section 5.3; the raise time set to 5 s): idle past the raise time nothing is sent, and once a megabyte flows after it a new search finds 1,452. Breaks caught: no search after the raise time; a search while idle.
- Windows that grow (RFC-0019 section 9, v0.71.0): 8 MiB over the 20 ms round trip of the simulated network take less than four tenths of the time with growth on (0.22 s against 1.09 s; with the windows grown but the send buffer fixed it would not); with growth on and a reader that reads nothing, six streams of 2 MiB leave both sides holding what they hold with fixed windows (under 1.5 MiB each), and once read everything arrives. A receiver that grants a 16 MiB stream window and 24 MiB for the connection from the start and then has every datagram toward the sender dropped: the sender, growth on, writing six streams of 4 MiB, holds under 1.5 MiB - its buffers follow twice the congestion window, not the grant.
- 0-RTT (RFC-0021, v0.73.0): a first connection leaves a ticket that allows early data, and before it a client cannot open a stream; the next connection is told at once (`PROVEN_QUIC_EV_EARLY`), opens a stream before the handshake, and its request of 1,000 bytes, coalesced after its Initial, is answered 20 ms after it began - one round trip of the simulated network - with both sides saying early data was accepted. The same ticket again: refused by the server's register, the request sent again under 1-RTT and answered after two round trips. The first datagram (Initial and 0-RTT) lost: the request still arrives. Refused by a server whose windows are now 4 KiB, a client that sent 12 KB early closes with INTERNAL_ERROR, its own. A server without `early_data`: its ticket allows none, and the client opens no stream before the handshake. A 0-RTT packet that carries ACK, CRYPTO, HANDSHAKE_DONE, RETIRE_CONNECTION_ID or PATH_RESPONSE ends the connection with PROTOCOL_VIOLATION; STREAM and PING are taken.
- NEW_TOKEN (RFC-0021, v0.73.0): a first connection leaves the client a token of 37 bytes; the next connection, from another port, is validated with its first datagram, and a server that asks for Retries asks none of it; a token brought from another address counts as none (not dropped; with Retries asked for, one Retry); one more than a day old counts as none; without one, nothing changes; a token is taken out of the session once.
- Flow control and memory: with a reader that reads nothing, six streams of 2 MiB stop at the windows; the receiver holds less than its 1 MiB window and bookkeeping, the sender less than its 1 MiB send buffer and bookkeeping; once read, everything arrives. Five streams that fill the connection's window unread and are then reset by the sender give their bytes back: a new stream's 2 MiB arrive. (The fill runs the clock in steps of at most its three seconds: with the window full nothing is sent, and the next deadline is the idle timeout's.)
- A large fill remembered, then forgotten (RFC-0018 S-1): one stream whose send buffer a burst fills to 256 KiB, then small writes, each acknowledged before the next. The first small write gets the burst's capacity in one allocation (an allocator that records sizes), each later one an eighth less, until the buffer is small enough to be kept and nothing more is allocated. The receiving side's buffer the same way: a reader that stops lets a burst of 256 KiB fill it, then reads it all, and the small writes after are received into 256 KiB, 224 KiB, 196 KiB and so on. Planted: no decay on either side (every write allocates 256 KiB) and no memory of the burst (the first allocates 2 KiB) each fail it.
- Changed packets: every datagram captured in a handshake and a small transfer, delivered again with a bit changed (each of the first 64 bytes' bits, then every 29th) and cut short (each of the first 64 lengths, then every 17th) - about 21,000 datagrams - is dropped; delivered again unchanged, not one packet is processed a second time (RFC 9000 section 12.3); neither side closes or is told to, and a new transfer goes through.
- Congestion control (RFC-0033), the controller alone on a model of the path (every round trip acknowledges the window in datagrams of 1,200 bytes), from congestion avoidance at a window with one loss: CUBIC keeps 0.7 of the window and NewReno half; at 100 ms and 1.25 MB CUBIC is back in 9 to 11 s (RFC 9438's K is 9.2 s) and NewReno in 50 to 55 s; at 300 ms and 4 MB CUBIC in 13 to 16 s and NewReno in 490 to 510 s (before v0.97.0 NewReno's step was divided away above 1.44 MB and it did not come back); at 1 ms the two within half again of each other (the Reno-friendly region); fast convergence remembers 0.85 of a window lost below the last maximum.

The suite is a skip in a build with `PROVEN_NO_HTTP3`.
- ECN (RFC-0035; RFC 9000 section 13.4): on a network that carries the marks both sides validate the path and every packet goes marked ECT(0), counted on arrival; a path that bleaches the marks, rewrites ECT(0) to ECT(1), drops what is marked, or starts bleaching after it was validated ends ECN on both sides and the transfer completes unmarked; a peer that reads no marks reports no counts and this side stops marking; CE marks are counted, acknowledged and answered as congestion with nothing lost, the window ending below that of the same transfer without them; after the server's path moves, ECN is tested and validated again there.
- QUIC version 2 (RFC-0036): a client starting in 2 is answered in it with no Version Negotiation, every long header of both sides in 2; a server allowed to move a version-1 client that lists 2 does, and the connection carries on in 2 (without the switch it stays in 1); the ticket of such a connection makes the next start in 2, resume and send early data, while a connection in 1 neither offers it nor writes early; a version-1 ticket's early data is taken by a server that moves to 2, every 0-RTT packet - those sent after the client followed the server - in version 1; a client restarted in 2 by a Version Negotiation refuses a server that lists 1; a client in 1 that says it chose 2, and a server that says it chose a version never offered, are refused with VERSION_NEGOTIATION_ERROR; a Version Negotiation listing only 2 ends the attempt with 2 to start again in, one listing the version started in is ignored; a Retry of another version is dropped; a version-1 NEW_TOKEN token presented in 2 validates nothing.
- AEAD limits (RFC 9001 section 6.6; D-60), the counts put in place by an internal call: under AES-GCM a key at 2^23 - 2^16 packets with nothing acknowledged closes both sides with AEAD_LIMIT_REACHED, and one that may be updated is updated instead; ChaCha20-Poly1305 goes on. A forgery that brings the failed opens to the integrity limit (2^52, 2^36) closes the server with AEAD_LIMIT_REACHED; one short of it does not.
- A random source that fails (D-58): each side's TLS source failing from its n-th draw on, for every n a connection takes, with and without a Retry, a handshake and a stream each way: the side ends with `PROVEN_ERR_IO` at its creation, closes with INTERNAL_ERROR or CRYPTO_ERROR 0x150 (the TLS handshake's internal_error), or - the server before it has a connection - sends nothing; or the connection carries the data, a NEW_TOKEN left out.
- Streams the reader stops: forty stopped at different moments, some reset too, on a 64 KiB connection window, without loss and with 5% loss; a megabyte still arrives afterwards. Without the credit for what comes after the stop, the window is gone after a few.
- The same where all but the reset was lost, and where the stopped stream has nothing else to wait for: forty requests one after another, each answer begun.
- Streams by priority (RFC-0087), a packet at a time: urgent bytes written, an urgency set, and one asked for, each go in the next packet; incremental streams share the line beside one that is not.

Failure tip: inspect `net/src/quic_conn.c` (for the datagram size: `pm_next`, `pm_passed`, `pm_lost`, the probe in `proven_quic_conn_send`, and the fallbacks in `detect_lost` and `on_loss_timeout`). The network and the clock are the test's own, so a failure repeats with the same seed. Not covered here: another implementation over real UDP - the private check runs aioquic against this library through a lossy relay, in both roles.

### `tests/test_unit_qpack` - QPACK: header compression for HTTP/3

Intent: verify QPACK (RFC 9204; RFC-0017 Q-3) with a dynamic table of capacity 0, where nothing is kept from one field section to the next, and the decoder and the encoder with a dynamic table (RFC-0032). Internal code, reached through `net/src/proven_internal_h3.h`.

Sub-checks:

- The static table this build is linked with: seven entries spot-checked, each encoded as one indexed field line at its own index and decoded back; every index from 0 to 98 decoded, 99 refused.
- RFC 9204 appendix B: B.1's field section decoded to `:path: /index.html`, and this encoder making the same choice (the static name, a literal value) with the value Huffman-coded in 8 bytes. B.2 to B.5 need a dynamic table and are refused: their field sections with QPACK_DECOMPRESSION_FAILED, their encoder-stream instructions (a capacity, inserts, a duplicate) with QPACK_ENCODER_STREAM_ERROR, a Section Acknowledgement and an Insert Count Increment with QPACK_DECODER_STREAM_ERROR; a Stream Cancellation is taken.
- The encoder's choices: a whole static field indexed, a static name with a literal value, a literal name; Huffman only where shorter; the never-indexed bit on a marked field and always on `authorization`; less room than the bound refused before a byte is written.
- RFC 7541 appendix C's header lists and four thousand generated ones (names from the table and not, values of every byte, up to 290 bytes) through the encoder and decoder: the same fields and the same marks back.
- Twenty-two malformed sections refused with QPACK_DECOMPRESSION_FAILED: an empty or half prefix, a Required Insert Count of 1, a sign bit with a Required Insert Count of 0 (a negative Base), each representation that refers to the dynamic table or past the Base, and a dynamic reference below a Base above 0 (up to v0.107.2 looked up, without a table, in the table that is not there), static index 99 in either form, values and names cut short, a length past 2^62, Huffman padding of eight bits and EOS inside a string. A prefix alone is an empty list.
- Limits: a list of exactly the byte limit taken and one byte over refused, one field over the array refused, a scratch too small refused; a dynamic reference after the scratch filled is still found.
- The peer's encoder and decoder streams fed a byte at a time: a capacity of 0 taken, a capacity of 31 refused at its last byte, Stream Cancellations of one and two bytes taken, an integer that does not end refused, and each instruction a table of capacity 0 cannot take refused with its code.
- Every truncation and every single-bit change of an encoded section of seven fields refused or decoded within bounds.
- The decoder with a dynamic table (RFC-0032): a table under 32 bytes or over 1 MiB refused; against a table of 220 bytes, RFC 9204 appendix B - B.2's section before its inserts is PROVEN_ERR_AGAIN (it needs two), B.2's encoder stream fed a byte at a time makes the capacity and two inserts, then the section decodes to `:authority` and `:path` after the Base; its Section Acknowledgement is the appendix's `84`; B.3's insert with a literal name and its Insert Count Increment `01`; B.4's duplicate and its section of a dynamic, a static and a dynamic field, its Stream Cancellation `48`; B.5's insert evicts the oldest entry, which is then refused while the new one decodes. Refused: a Required Insert Count above what the section needs, a reference at or past it, an encoded count beyond twice the table's entries, a negative Base, a capacity over the maximum and an entry larger than the table (QPACK_ENCODER_STREAM_ERROR). Huffman-coded name and value inserted and decoded back; five hundred random splittings of B.2 to B.4's encoder stream build the same table.
- The encoder with a dynamic table (RFC-0032): a table larger than the peer allows, or under one entry, refused; RFC 7541 appendix C's header lists three times through an encoder and a decoder of 4,096 bytes with every instruction carried both ways - each list decoded alike, no section referring past the entries the decoder acknowledged, the first list again in under a third of its first size (22 bytes, then 3); a 256-byte table where a section referring to the oldest entry is held unacknowledged while fifty new fields want room - inserting stops at six entries, the held section still decodes, and once it is acknowledged the next insert goes; a short cookie, an `authorization` and a field marked sensitive not inserted, a plain one inserted; an acknowledgement of no section, an increment of 0 and one past what was inserted refused (QPACK_DECODER_STREAM_ERROR), a Stream Cancellation of a stream with nothing outstanding taken.

The suite is a skip in a build with `PROVEN_NO_HTTP3`.

Failure tip: inspect `net/src/qpack.c`. The table (`net/src/qpack_static.h`) and the vectors (`tests/test_unit_qpack_vectors.h`) are generated from the RFC's text by a private program: regenerate, do not edit. Not covered here: another implementation - the private check runs every header list of the HPACK corpus through pylsqpack (aioquic's) and this library both ways.

### `tests/test_unit_h3_conn` - HTTP/3 connections

Intent: verify the HTTP/3 connection (RFC 9114; RFC-0017 Q-3) over two QUIC engines on this test's simulated network, and every code of RFC 9114 section 8.1 and RFC 9204 section 6 that this side acts on, produced by the input that should produce it. Internal code, reached through `net/src/proven_internal_h3.h`; it borrows the QUIC connection and does no I/O of its own.

Sub-checks:

- Requests and responses: GET with bodies of 0, 1, 1,000, 16,384, 16,385 and 300,000 bytes; POST with 200,000 bytes and with 5,000 bytes and trailers, checked by the server; a response with trailers; an interim 103 before a 204; HEAD with a content-length and no body; an unknown path. Every body is checked against a pattern of its length and offset; sends that were cut short go on only when the connection says the stream is writable. Idle, a connection holds its 16 KiB read buffer and its control stream: under 20,000 bytes.
- The connection's send buffer, shared: eight POST bodies of 200,000 bytes, sent only when told, together pass QUIC's 1 MiB connection send buffer though each fits its stream's; every one is answered - the streams the connection held back are told when another stream's data is acknowledged (without that, this stalled).
- A hundred requests at once with 5 percent loss, reordering and duplication: each whole; the 101st is PROVEN_ERR_BUSY and goes through once streams have ended.
- A paused stream: a client that pauses a 2,000,000-byte download at its first piece stops the server near the stream's window and send buffer (between 262,144 and 562,144 bytes sent); resumed, all of it arrives.
- A response before its request's end: the client is asked to stop sending its body with H3_NO_ERROR and the response still arrives.
- GOAWAY from the server and from the client: the request in flight is answered, a server's GOAWAY names the first request it did not act on, no new request is accepted, and both sides close with H3_NO_ERROR once the last stream has ended and what was sent is acknowledged. A request above a server's GOAWAY is reset with H3_REQUEST_REJECTED; a client's request above one ends with that code. In two steps (RFC 9114 section 5.2): a server's first GOAWAY names 2^62-4, a request the client sent before hearing it is answered, the server does not close on it, saying it again sends nothing, and the last one names the first request not acted on - then the close with H3_NO_ERROR. With nothing open and a raw peer that never closes on its own, the first goodbye keeps the connection and the last closes it.
- An end with no bytes behind a queued head: five downloads hold the server's 1 MiB send buffer, and a response head of a hundred bytes after them waits in HTTP/3's queue; `proven_h3_send_data` with nothing and the end is taken, and the response ends behind its head. (Before this was fixed the end was dropped when a head was queued, and a caller that does not offer it again never ended the response.)
- Eighty-one scripts in which one side writes raw QUIC streams: H3_STREAM_CREATION_ERROR (a server's bidirectional stream, a second control, encoder or decoder stream, a client's push stream; an unknown stream type is asked to stop with it and the connection stays); H3_CLOSED_CRITICAL_STREAM (a control or QPACK stream ended or reset, STOP_SENDING on this side's control stream; a stream reset before its type was read is tolerated); H3_FRAME_UNEXPECTED (DATA before HEADERS, HEADERS or DATA after trailers, a second SETTINGS, control frames on a request stream, DATA, HEADERS and PUSH_PROMISE on the control stream, HTTP/2's four reserved types, MAX_PUSH_ID to a client, PUSH_PROMISE to a server); H3_FRAME_ERROR (payloads with a byte too many or too few, a stream ended inside a frame, its header or DATA); H3_EXCESSIVE_LOAD (SETTINGS of 20,000 bytes, a GOAWAY that says it is a gigabyte); H3_ID_ERROR (a GOAWAY larger than before or not a request stream, any push, MAX_PUSH_ID made smaller); H3_SETTINGS_ERROR (a known setting twice, HTTP/2's settings); H3_MISSING_SETTINGS; H3_REQUEST_INCOMPLETE both ways; H3_MESSAGE_ERROR (a malformed head, `https` with neither `:authority` nor `Host` - with `Host` and no `:authority` it is taken - `:protocol`, a content-length the DATA does not match, a HEADERS frame of more than twice the limit, a 101, an interim response the stream ends on); the three QPACK codes. Unknown settings and frames, a capacity of 0 and a Stream Cancellation are taken.
- Codes this side sends of its own: H3_REQUEST_CANCELLED when a stream is given up, and reported when the peer resets one; H3_EXCESSIVE_LOAD after one more reset than `max_reset_debt` allows; H3_INTERNAL_ERROR, and the peer told, when the HTTP/3 side's memory runs out; a list larger than the peer's SETTINGS_MAX_FIELD_SECTION_SIZE refused before it is sent.
- A request stream's bytes with one bit changed, every fifth bit: each change closes the connection with a code, resets the stream with one, or is taken as another request.
- The QPACK dynamic table (RFC-0032), a server with a table of 220 bytes and a raw client: a request head that needs two inserts waits (no request, the connection stays) and is taken once the encoder stream brings them, its `:path` from the table; the server's decoder stream is its type, Insert Count Increment 2 and the Section Acknowledgement of stream 0 (`03 02 80`); a waiting stream reset is cancelled on it (`03 40`); two waiting streams where one may is QPACK_DECOMPRESSION_FAILED; an insert larger than the table is QPACK_ENCODER_STREAM_ERROR.
- Both encoders with a table (RFC-0032): client and server each with 4,096 bytes, sixty requests with the same custom fields under 2 percent loss and 5 percent reordering, each answered whole; the client's encoder inserted its fields and the server acknowledged every one, the server's likewise for the client, and each decoder holds what the other inserted; the connection stays.

The suite is a skip in a build with `PROVEN_NO_HTTP3`.

Failure tip: inspect `net/src/h3_conn.c`: `req_step` and `req_headers` for request streams, `ctl_step` and `ctl_frame` for the control stream, `uni_step` for stream types, `h3_quic_event` for what QUIC reports, `proven_h3_conn_poll` for the order of work and the close after GOAWAY. The network and the clock are the test's own, so a failure repeats with the same seed. Not covered here: another implementation over real UDP - the private check runs aioquic's HTTP/3 against this library in both roles. H3_GENERAL_PROTOCOL_ERROR (sent when the peer allows this side no unidirectional stream) cannot be produced here: QUIC's configuration has no limit of 0.

### `tests/test_unit_tls12_keys` - TLS 1.2 PRF, key block and records against known answers

Intent: verify the parts of TLS 1.2 below the state machine - the PRF, the extended master secret, Finished, the key block, record protection for the six AEAD suites - against a script of known answers. Internal code, reached through `net/src/proven_internal_tls.h`.

Sub-checks:

- The PRF: 18 outputs, the first two being the test vectors published on the IETF TLS list for SHA-256 and SHA-384.
- The extended master secret (RFC 7627) from a premaster secret and a session hash, and the client's and the server's Finished values: four of each, over both hashes.
- For each of the six suites: the keys installed from the key block, then eight records in the two directions - handshake, application data from an empty record to 52 bytes, an alert - each sealed to exactly the expected bytes, and the expected record opened again to its content.
- What record protection refuses, for an AES-128-GCM, an AES-256-GCM and a ChaCha20 suite: a changed tag, a changed content type, a record sealed for the other direction, one cut short by a byte, the same record a second time, and lengths below a tag or above the maximum; a record is its content, a 16-byte tag and, with AES-GCM, an 8-byte explicit nonce.
- Suite numbers that are no suite here (a TLS 1.3 suite, two 3DES suites) are not found.

Failure tip: inspect `net/src/tls12_keys.c`. The letter printed on failure names the operation (the test's header comment lists them). `tests/test_unit_tls12_vectors.h` is written by a private generator whose own PRF first reproduced the two published vectors. Not covered: there is no published trace of a whole TLS 1.2 handshake to replay, as RFC 8448 is for 1.3 - agreement of the handshake with other implementations is checked in a private interoperability run; and this is not a handshake.

### `tests/test_unit_tls_legacy` - the legacy TLS set below the state machine

Intent: verify the pieces under the legacy TLS set - what CBC suites, key exchange by RSA (the client's encryption) and by finite-field Diffie-Hellman, and TLS 1.0 and 1.1 are built from - against values computed outside the library, and what each must refuse. Internal code, reached through `net/src/proven_internal_tls.h`.

Sub-checks:

- A script of 389 known answers, replayed: ten AES-CBC texts encrypted and decrypted (the first two are SP 800-38A F.2.1 and F.2.5), each way with the processor's cipher and with the portable one, the IV left as the last block; twenty-three HMACs with MD5, SHA-1 and SHA-256 (RFC 2202 and RFC 4231 cases first), each with its message split at every place; ten outputs of the TLS 1.0 PRF; 118 CBC records - the three MACs, both MAC orders, the chained IV of TLS 1.0 and the explicit one of 1.1 and 1.2 - sealed to exactly the expected bytes and opened; 54 with more padding than needed, opened; 162 spoiled ones (a padding byte, the padding length, the MAC, the content, a block cut off), refused; twelve Diffie-Hellman exchanges over the six groups, public value and shared secret.
- Record lengths: every length shorter than a record is refused in both MAC orders and with both kinds of IV, and one above the maximum.
- Diffie-Hellman: the server's group is 2048 bits and known with generator 2; generator 3, a prime with a bit changed and half a prime are not known; a peer's value of 0, 1, the prime, the prime less one, one longer than the prime and an empty one are refused, and 2 and the prime less two are taken; exponent lengths for the three sizes.
- RSA for key exchange (the client's half; the library has no server's): a premaster encrypted under the public key is as long as the modulus and, opened by the test with the private exponent, is `00 02`, nonzero padding that is the random bytes given, `00` and the premaster; other random bytes give another encryption; random bytes that are zero are replaced, so the padding still has none; a message that leaves less than eight bytes of padding is refused and one that leaves exactly eight is taken.
- The signature of TLS 1.0 and 1.1: 36 bytes signed without a DigestInfo verify as such, not with a bit changed, not as 35 bytes; a signature with a DigestInfo is not accepted as one without.
- Key block layout: for five CBC suites in every version they exist in, the two directions have different keys and each side opens what the other seals and not its own; the suite table holds twenty-seven suites, the twenty-one legacy ones last, and no 3DES or RC4 suite.

Failure tip: inspect `net/src/tls_legacy.c`, `crypto/src/dh.c`, the CBC functions of `crypto/src/crypto_aes.c`, and the key-exchange functions of `crypto/src/crypto_rsa.c`. `tests/test_unit_tls_legacy_vectors.h` is written by a private generator with Python's `hashlib` and `hmac` and another library's AES; the Diffie-Hellman primes in it are read from the library's source, so that part checks the arithmetic and not the constants (those were checked against two other implementations when they were added). Not covered: that opening a CBC record takes the same time whatever its padding - no test here can see that; a private check runs the code under a tool that reports any branch or index that depends on the decrypted bytes.

### `tests/test_unit_tls_adversary` - the TLS engine against a peer that misbehaves

Intent: verify RFC-0068 M5's list - each side refuses at once, with the alert the RFC names, whatever a peer sends out of turn or changes in a hello.

Sub-checks:

- The state matrix: a client and a server hand records across one at a time, and either side is stopped before each record it reads - TLS 1.3 and 1.2, each with and without a client certificate. There the next record is replaced by one the test makes under the keys that side reads with (`proven_tls_test_forge_in_`): every handshake type RFC 8446 Appendix A or RFC 5246 does not allow in that state (all of both RFCs' types and one of neither, KeyUpdate before Finished among them), application data before the handshake ends, and an empty handshake record. Each must end with `PROVEN_ERR_PROTOCOL`, unexpected_message as the only record written, the connection not up, and later calls `PROVEN_ERR_INVALID_STATE`; an empty record in the clear is refused before its type is read, with record_overflow (the engine's choice: the RFCs forbid sending one and name no alert). A fatal alert in each state ends the connection with nothing written back. 971 cells; every state of the engine is reached but `S_WAIT_EOED` (early data: test_unit_tls's 0-RTT cases). Letting a KeyUpdate through in `C_WAIT_CV` fails it (checked by mutation).
- A ClientHello changed: supported_groups twice, an X25519 share of zeros, a P-256 share off the curve (illegal_parameter, the engine's choice where the RFC names none); supported_versions with only a draft version (protocol_version); no suite the server has (handshake_failure).
- A ServerHello changed: a suite not offered, a group with no share sent, supported_versions naming a version not offered or TLS 1.2, server_name, a cookie outside a retry, or one of TLS 1.2's extensions the client's hello carries (extended_master_secret, renegotiation_info, ec_point_formats, session_ticket, encrypt_then_mac) - each an extension known and out of place (illegal_parameter, RFC 8446 4.1.3, 4.2.1, 4.2); supported_versions of three bytes (decode_error); an extension of a type the client does not know (unsupported_extension, 4.2); an X25519 share of zeros, key_share twice (illegal_parameter, the engine's choice).
- An EncryptedExtensions holding key_share, supported_versions, extended_master_secret or session_ticket (illegal_parameter: known and out of place) or a type unknown (unsupported_extension); the control, an empty one, is taken.
- A HelloRetryRequest for a group already shared or never offered (illegal_parameter), and a second one (unexpected_message). The server sends no cookie, so a changed cookie has nothing to test.
- The hybrid group X25519MLKEM768 (RFC-0084): a client's share a byte short or long, with a value of 3329 in its encapsulation key, with zeros for X25519, or with its parts in the wrong order, a server's share a byte short or long or with zeros for X25519, a ServerHello for a group listed but not shared, retries for the hybrid and for X25519 when both were sent, a retry for a group the client does not list, a first hello repeated after a retry, and a ServerHello for X25519 after a retry for the hybrid: illegal_parameter each. A second, bad share for the hybrid after a good one changes nothing. A bit of the ciphertext changed: the hello is taken, the next record gives bad_record_mac. The two X25519 values in a hello are the same.
- A resumption's ClientHello: each of the binder's 32 bytes changed (decrypt_error); each byte of the ticket changed, never a resumption (no pre_shared_key in the ServerHello, where the unchanged ClientHello gets one).
- A TLS 1.3 CertificateVerify, to either side, under a scheme the peer's P-256 key cannot use or one never offered, and to a client whose server holds an RSA key, under rsa_pkcs1_sha512 (for certificates only): illegal_parameter, the engine's choice. The controls, the key's own scheme with a wrong signature, get decrypt_error.
- A TLS 1.2 ClientKeyExchange: an X25519 key of zeros, one a byte short, a P-256 point off the curve (illegal_parameter, the engine's choice); the controls, the X25519 base point and the P-256 generator, are taken.

Failure tip: the failing line names the scenario, the side, the state and the message; inspect `client_message`, `server_message`, `client12_message`, `server12_message`, `handshake_bytes` and the hello parsers in `net/src/tls13.c`. Not covered: TLS 1.0 and 1.1 states, and records under a CBC suite (the forging hook does not make them).

### `tests/test_unit_tls` - the TLS engine

Intent: verify the TLS state machine in both versions, both roles, with no network: a client connection and a server connection wired back to back in memory, the test carrying the bytes. The clock and the random source are the test's own, so every run is the same run.

Sub-checks:

- A self-signed identity: the internal `proven_tls_self_signed_` (public as `proven_tls_self_signed` until v0.78.0) makes PEM the strict reader parses - version 3, Ed25519, self-issued, exactly the period asked for, the DNS name and both addresses, usable by a server and a client; a client holding the certificate connects to a server holding the key, and one second past the end it has expired; no names, an empty name, an empty period and a small buffer are refused; a period across 2050 round-trips through both time encodings.
- RSA keys for this side: a server with a 2048-bit RSA key in PKCS #8, and the same key as an `RSA PRIVATE KEY` file, complete a handshake and carry data; twelve more handshakes on one configuration all complete; a session from an RSA handshake is resumed; an RSA certificate with a P-256 key, the reverse, and an RSA certificate with another RSA key are `PROVEN_ERR_INVALID_STATE`; a 1024-bit RSA key is `PROVEN_ERR_INVALID_FORMAT`; with the size limit lowered by the test hook, RSA on both sides (a client certificate), and a certificate the test's issuer signed with RSA verified by one client and refused by another.
- Configuration: every option error is reported by `proven_tls_config_create` - missing anchors, `PIN_ONLY` without pins, a certificate without a key and the reverse, PEM with no certificate or no key, something labelled an RSA key that is not one (`PROVEN_ERR_INVALID_FORMAT`), a P-384 key (`PROVEN_ERR_UNSUPPORTED`), a key that is not the certificate's (`PROVEN_ERR_INVALID_STATE`), client authentication without anchors, an empty ALPN name; the `EC PRIVATE KEY` form is accepted; a config with no certificate cannot serve; a client needs a name of at most 253 bytes.
- Handshakes: the three cipher suites by the two server key types, each established with the server's key hash as the client verified it, and data of 1, 1,000, 16,384, 16,385, 100,000 and 150,000 bytes in both directions; the same handshake delivered a byte at a time; `NEED_MORE`, writes refused after `proven_tls_close`, data before a close delivered and then `PROVEN_ERR_EOF`, the other direction still open; a HelloRetryRequest to P-256 (whole and a byte at a time); key update from each side.
- ALPN: the server's first choice among the client's offers; nothing in common ends with `no_application_protocol` and `PROVEN_ERR_PROTOCOL` on both sides; a server with no list agrees on none.
- Verification: an unknown CA (`PROVEN_ERR_UNTRUSTED`, fault `NO_ISSUER`, alert `unknown_ca`, and the server told), another name (`PROVEN_ERR_NAME_MISMATCH`), an expired certificate and a clock before the validity period, each with its alert; after a failure every call is `PROVEN_ERR_INVALID_STATE`. Pins: `PIN_ONLY` ignores name, chain and dates; an unpinned key is refused with `PIN_MISMATCH`, also when the chain is good.
- Client certificates: required and given (the server holds the key hash and, when configured, the certificate); required and absent (`certificate_required`, and the client learns on its next read); requested and absent (let in, no key reported); a certificate under an unknown CA refused even when only requested.
- Resumption: a first handshake leaves a ticket; the second resumes on both sides with the original server key reported; through a HelloRetryRequest; not under a suite with another hash; not for another server name; a damaged ticket falls back to a full handshake; a good ticket with a wrong key behind it is a fatal `decrypt_error`; one second inside and one past the lifetime; a ticket under a key replaced twice; a server set to issue none.
- TLS 1.2: three ciphers by three kinds of server key (P-256, Ed25519, RSA), each established as TLS 1.2 with the suite for that key and data of 1 to 150,000 bytes each way, `proven_tls_key_update` unsupported; the key exchange on P-256 a byte at a time; which version each pairing of default, 1.2-only and 1.3-only configurations agrees on, the two that agree on none ending with `protocol_version`, and a reversed or unknown version range refused as `PROVEN_ERR_INVALID_ARG`; a server that answers 1.2 although it could speak 1.3 refused by a client that offered 1.3 (`illegal_parameter`) and accepted by one that did not; a peer without the extended master secret refused by each side (`handshake_failure`); a 1.2 hello carrying the fallback signal refused by a server that speaks 1.3 (`inappropriate_fallback`) and accepted by one that does not; a ChangeCipherSpec before the client's key exchange, and one in place of the server's certificate, refused (`unexpected_message`); a HelloRequest and a second ClientHello declined with the connection carrying on, and a peer that keeps asking given up on; client certificates required and given (P-256, RSA), required and absent, requested and absent, and an Ed25519 client key presenting none; tickets - resumed with the server's key remembered, a 1.2 session not used by a 1.3 handshake nor the reverse, not for another name, not past its lifetime, not from a server with resumption off, not under another server's keys; and a single-bit change at every fifth byte of each direction of a 1.2 handshake, with at most the unauthenticated record-version bytes going unnoticed (none did in the run recorded here).
- The legacy set: a server over a configuration with RSA key exchange refused (`PROVEN_ERR_INVALID_ARG`, an RSA and a P-256 one) and a client made over one (v0.78.0); then, against servers that allow everything else, the fifteen legacy suites without RSA key exchange in TLS 1.2 and the six of them with a SHA-1 MAC in 1.1 and 1.0, the CBC ones with and without encrypt_then_mac (51 handshakes; the client's RSA key exchange has no server in this library and is run against other implementations'), each agreed with data of 1 to 20,000 bytes each way; an Ed25519 server key with a CBC suite in 1.2 and refused to a 1.1 client; a minimum below 1.2 without the CBC bit, an unknown legacy bit and SSL 3.0 refused as `PROVEN_ERR_INVALID_ARG`; a default server refusing each of the twenty-one (`handshake_failure`) and a default client refusing a server that picks one of the fifteen (`illegal_parameter`); one bit not standing for another; two sides that allow everything still agreeing on an ECDHE suite with an AEAD; a hundred pairs of version ranges, each giving the newest version both allow or `protocol_version`; a server that answers 1.0 though it speaks 1.2 refused by a client that offered 1.2, and a fallback signal in a 1.1 hello refused; a peer without the extended master secret refused by each side unless that side's configuration allows it, then connected with no session kept, a required client certificate making the server refuse outright and a requested one not asked for or not shown; P-256 and RSA client certificates in 1.1 and 1.0, and none or an Ed25519 one refused; a 1.1 and a 1.0 session each resumed in its own version, not honoured where 1.2 is agreed and not offered by a client that no longer allows its version, a 1.2 CBC session resumed under its suite with and without encrypt_then_mac and not offered by a default client; a bit changed in six places of a CBC record in each version and both MAC orders always answered `bad_record_mac`; a hundred bytes written as one record in 1.2 and 1.1 and two in 1.0; a Diffie-Hellman prime that is not known (`insufficient_security`) and a value of 1 from either side (`illegal_parameter`); what an idle TLS 1.0 CBC pair holds (at most 3,000 bytes, 2,900 before the exporter's secret (v0.133.0), printed; a pair with no CBC suite holds what it did before the legacy set existed); and a single-bit change at every fifth byte of a TLS 1.0 handshake, with the record-version bytes the only ones that go unnoticed (three, printed).
- Early data over TCP, passed over (RFC 8446 section 4.2.10): a client that offers early data (with a ticket that allows it) to a server whose owner did not ask to take it, followed by records of type application_data the server cannot open. Three records are passed over, the client is told its early data was refused, and the handshake resumes and carries data; with a ticket the server cannot open (another server's), a full handshake; through a HelloRetryRequest; three records of the largest size are within the 64 KiB bound and four are not (`record_overflow`, the length being over RFC 8446 section 5.4's inner limit; `unexpected_message` after a HelloRetryRequest); 1,000 empty records pass and 14,000 do not, each record charged its header; after a hello that did not offer early data one such record ends the connection, with and without a HelloRetryRequest.
- Early data over TCP, taken (RFC-0027): a server that takes early data issues a ticket allowing 16,384 bytes; the next connection's request, written before the handshake, is read by the server as early data, whole, both sides report it accepted, the server answers before the client's Finished (0.5-RTT), EndOfEarlyData and Finished complete the handshake, the client reads the answer, and 30,000 bytes each way follow with nothing marked early. Refused, the handshake still completing and nothing read early: the same ticket again (the register), a server whose owner did not ask, a hello read 12 s after it was made (the 10 s window), a HelloRetryRequest (the second hello in the clear). 20,000 bytes against the 16,384 allowed: `unexpected_message`. A client configuration without `early_data`, or a client not made to offer it, offers none; one that is offers it with 16,384 bytes of room. A server without `early_data` issues tickets that allow none. Five planted breaks (no EndOfEarlyData, no limit, no owner opt-in, early keys kept through a retry, no 0.5-RTT write) each fail one of these.
- The exporter (v0.133.0, RFC 8446 section 7.5): before the handshake `PROVEN_ERR_INVALID_STATE`; client and server export the same 32 bytes under RFC 9266's label; an empty context is no context; a context, another label or another length (64 bytes do not begin with the 32) changes the bytes; a KeyUpdate does not; a label of 249 bytes is taken and 250 refused; 8,160 bytes under SHA-256 and 12,240 under SHA-384 agree, one more is `PROVEN_ERR_INVALID_ARG`; a resumed connection exports the same on both ends and not what the first did; a TLS 1.2 connection says `PROVEN_ERR_UNSUPPORTED` on both ends.
- A login tied to its connection (RFC-0085 section 4.4): OPAQUE's three messages as application data, with the exporter's bytes as context. On one connection both sides accept and hold one session key; a relay that passes every message unchanged between two connections is refused by the client and by the server; the same relay succeeds when neither side gives a context, so the context is what stops it; a resumed connection carries a login of its own, and one across it and the connection it resumed is refused.
- Memory: an idle client and server together hold at most 2,700 bytes (measured and printed; 2,600 before v0.133.0, whose exporter secret is 48 bytes a connection), a TLS 1.2 pair exactly the same, and a destroyed pair has freed everything.
- A quiet connection gives its keys back (RFC-0025 step 3, `proven_tls_compact_`): a connection with no keys yet refuses; for the three TLS 1.3 suites and three TLS 1.2 AEAD suites, both sides compacted (and a second compaction refused), data both ways remakes the keys and frees nothing more, compacted again a key update (1.3) and data both ways, and a pair destroyed while compact leaves nothing; each connection gives back its two expanded contexts less the seeds it keeps (over 600 bytes; printed).
- A lying wire: a single-bit change at every seventh byte of each direction of the handshake never leaves both sides established; an HTTP request, a record claiming 65,535 bytes, application data before a handshake, a fatal alert, and a plaintext handshake record on an established connection are each refused with the stated alert; a run of ChangeCipherSpec records is tolerated briefly and then refused; key-update requests (forged under the peer's real keys) are answered, and refused once the unsent answers pass the output limit.
- RFC 8448 sections 3 and 7 through the client: given the trace's ClientHello and X25519 key, the client accepts the server's records and produces exactly the client's - the Finished record, the application data record, the close - byte for byte.
- Key-exchange groups (RFC-0084): a group unknown, named twice, more than there are, a count without a list, and X25519MLKEM768 alone with TLS 1.2 allowed are refused when the configuration is made; all 225 pairs of the fifteen ordered lists, in TLS 1.3, agree on the group a separately written rule names, with a HelloRetryRequest exactly where it says and handshake_failure where nothing is common; 196 pairs in TLS 1.2 pass over the hybrid; six rows of sessions made under one list and resumed under another, and a session record from before the field existed: a side that takes only the hybrid neither offers nor accepts what another group made; a TLS 1.2 key exchange signed by an honest server in a group the client did not list is refused; the default, 0-RTT over it, and the handshake a byte at a time.
- TLS 1.2 at its record limit, for an AES-GCM and a ChaCha20 suite, the count of records put at 2^24 - 2 on both sides by an internal call: two more records are written and read, the next write is `PROVEN_ERR_OVERFLOW` with nothing queued, and the other direction goes on.
- The renewal of an RSA key's blinding pair, the count of uses put at 65,533 by an internal call: five handshakes across the renewal all complete, and the count begins again at it.
- An id-RSASSA-PSS certificate (RFC 4055; D-61), the test issuer's 2048-bit key written so: for this side `PROVEN_ERR_UNSUPPORTED`; held by the test's server through an internal call, believed when the signature is labelled `rsa_pss_pss_sha256` in TLS 1.3 and 1.2, refused (`PROVEN_ERR_PROTOCOL`) when labelled `rsa_pss_rsae_sha256` and in TLS 1.0, as an rsaEncryption key labelled `rsa_pss_pss_sha256` is.
- A random source that fails (RFC-0068 A-6, D-58): with the operating system's source failing, `proven_tls_config_create` and the internal self-signed issuer give `PROVEN_ERR_IO`; with a source that fails from its n-th draw on, for every n a whole connection takes, either side, in TLS 1.3 with a P-256 and an RSA server key, after a HelloRetryRequest to P-256 and with an RSA client certificate, TLS 1.2 with both server keys, and TLS 1.0 with DHE and a CBC suite (a handshake and 3,000 bytes each way; 85 connections): the side whose source failed ends with `PROVEN_ERR_IO`; only the server goes on, and only when the failed draws are exactly its ticket's, its last (4 in 1.3, 3 in 1.2, none with CBC), the ticket then left out. The QUIC sweep holds the server to its NEW_TOKEN's one draw the same way. Ignoring the client's key-share draw, or every QUIC draw, makes them fail (checked by mutation). Not swept: RSA key exchange, which has no server here. No panic in any of them.

Failure tip: inspect `net/src/tls13.c`, `net/src/tls_config.c` and `crypto/src/cert_issue.c`. No key is stored in the tree: `tests/test_unit_tls_pki.h` derives keys from a fixed pattern and issues the certificates when the test starts, with the library's internal certificate writer. The RFC's records are in `tests/test_unit_tls_vectors.h`, written by a private generator. Not covered here: the server role against a published trace (RFC 8448's server key is RSA, which this version cannot sign with) - that is checked against OpenSSL and GnuTLS in a private interoperability run, as are both roles for every suite and group in both versions; `record_size_limit` from a peer; a ServerKeyExchange or CertificateVerify actually signed with SHA-1 (no SHA-1 scheme is offered or accepted, and no peer at hand will send one unasked).

### `tests/test_unit_crypto_rsa` - RSA signing

Intent: verify the private half of RSA - the constant-time exponentiation, signing by CRT with its check, blinding, the two encodings, reading and making keys - with keys the test makes when it starts, from a fixed seed. Internal code, reached through `crypto/src/proven_internal_crypto.h`.

Sub-checks:

- The exponentiation for secret exponents: twenty-four random powers modulo four primes agree with the plain square-and-multiply, exponents with leading zero limbs included; the zeroth power is one and the first is the base; a modulus of 2048 bits is within its bound and one a limb longer than the bound is refused.
- For a 2048-bit key, and (with the size limit lowered by the test hook) a 1024-bit one, for each of SHA-256, SHA-384 and SHA-512: a PKCS #1 v1.5 signature is accepted by the verifier, is what a plain exponentiation by `d` gives, is the same signature when blinded and again with the pair squared, and does not verify for another digest; a PSS signature is made and verifies with its salt length, another salt gives another valid signature, and an empty salt is not taken for one with a salt; PSS with a salt the modulus has no room for is refused.
- The moduli a key keeps: a key that was generated or read has its three moduli prepared, and a copy with them cleared - as a key filled in by hand would be - signs the same bytes plain and blinded, squares a blinding pair to the same pair and makes the same pair from the same seed; a key read back from DER has the same prepared modulus as the one it was written from.
- Forty squarings on, the blinding pair still cancels exactly.
- A wrong `dp`, `dq` or `qinv` yields no signature and nothing is written; a digest of the wrong length and a hash that does not exist are refused.
- An `RSAPrivateKey` written and read back is the same key; cut short, or with a byte after it, it is not a key; a modulus that is not the product of the two primes is refused; a 1024-bit key is not accepted for signing.
- Making a key: sizes outside 1024 to 4096 bits, sizes that are not a multiple of 64, and no random source are refused; a key has exactly the size asked for and two different primes; its `d` undoes its `e`.

Failure tip: inspect `crypto/src/crypto_rsa.c` (`rsa_private`, `rsa_garner`, `proven_crypto_rsa_blind_make`) and `proven_crypto_mp_pow_ct` in `crypto/src/crypto_mp.c`. Keys and random bytes come from fixed seeds, so a failure repeats exactly. Agreement with another implementation, and the absence of secret-dependent branches, are checked outside the suite and are not this test's.

### `tests/test_unit_tls_quic` - TLS 1.3 in QUIC mode

Intent: verify the TLS engine's QUIC mode (RFC 9001 sections 4 and 8): handshake bytes handed in and out one encryption level at a time, each level's traffic secrets handed out, the transport parameters exchanged, and QUIC's rules kept. Two engines back to back with no network; internal code, reached through `net/src/proven_internal_quic.h`.

Sub-checks:

- A handshake level by level: the ClientHello waits at Initial as one message with no record header, with an empty session id, the client's parameters in `quic_transport_parameters`, TLS 1.3 alone in `supported_versions` and three TLS 1.3 suites though the config allows 1.2, and no `record_size_limit` or TLS 1.2 extensions. Both sides complete with no error, reach the same secret at Handshake and at Application in each direction (and the two directions differ), read and write at Application, have each other's parameters and both name h3; no Initial secret comes from TLS; a dropped level's secrets are gone.
- The record interface is refused (`proven_tls_feed`, `_pending_output`, `_read`, `_write`, `_close`; `proven_tls_key_update` is unsupported); a KeyUpdate message from the peer ends the connection with 0x010a.
- Each suite, both key types, a HelloRetryRequest for P-256, a resumption from a ticket sent at Application, and a client certificate sent at Handshake: the same secrets on both sides; without the required certificate, 0x0174.
- What a QUIC-mode connection is made from: a config with no ALPN or no TLS 1.3, parameters over 1,024 bytes or missing, a server config with no certificate - refused; a TCP connection is not one in QUIC mode.
- Held to one protocol (v0.73.2; HTTP/3's `h3`, RFC 9114 section 3.1): a name the configuration does not list is refused on both sides; a client held to `h3` with `h2` and `h3` in its list offers `h3` alone, and a server that prefers `h2` agrees `h3`; a server held to `h3` agrees it though the client offers `h2` first; a held client against a server with `h2` alone, and a held server against a client with `h2` alone, end with `no_application_protocol` (0x0178).
- Breaches and their codes: no protocol in common (0x0178), and a hello with no ALPN at all (0x0178); a ClientHello at Handshake or Application, and the server's whole flight at Initial (0x010a); a client's parameter out of range and a server's missing `original_destination_connection_id` (0x08); a TCP ClientHello's session id (0x0a), and without it the missing parameters (0x016d).
- The key schedule is TLS 1.3's: a server over TCP refuses the QUIC-mode client's hello with `unsupported_extension` (110), as RFC 9001 section 8.2 requires of `quic_transport_parameters` over TCP; told by an internal test switch to pass the extension over, it answers that hello, the client's Handshake read secret opens every record after the ServerHello, and their EncryptedExtensions, lacking the parameters, is 0x016d.
- Early data (RFC-0021, v0.73.0): `early_data` with `no_resumption` is refused; a ticket made in QUIC under `early_data` allows it and the session keeps the protocol and the server's limits; the next ClientHello offers an empty `early_data` and both sides reach the same early secret, which the client can drop. The server refuses, and the connection still resumes: the same ticket again; a captured ClientHello replayed at once and 30 s later (taken once); a hello never seen, 12 s after it was made; a second ticket while a register of one is full; a server whose limits changed; a connection that agreed ChaCha20 on a ticket made under AES-128-GCM (both SHA-256); a HelloRetryRequest (the second ClientHello carries no `early_data`, and the client counts its early data as refused); another protocol than the ticket's. A client refuses an acceptance for another protocol than its session's (`illegal_parameter`) and a QUIC ticket that allows 16,384 bytes of early data (PROTOCOL_VIOLATION). A client without `early_data` offers none; a server without it issues tickets that allow none; a ticket made over TCP never allows it. A NEW_TOKEN token kept in the session survives the ticket after it, is taken once, and one of 256 bytes is not kept.
- Flights fed a byte at a time and in pieces of 7 and 64 complete with the same secrets.
- Every single-bit change of the Initial and Handshake flights in both directions (6,920 handshakes) leaves the pair unestablished: 6,854 end with an error code, 66 wait for bytes that never come (a length made longer).

The suite is a skip in a build with `PROVEN_NO_HTTP3`.
- X25519MLKEM768 (RFC-0084): the client's two private values are found among the bytes it drew, the ML-KEM and X25519 secrets are computed from the hellos with the public functions, and the handshake secrets derived from the 64 bytes by a key schedule written out in the test equal the engine's.

Failure tip: inspect the QUIC-mode parts of `net/src/tls13.c` (`quic_emit`, `keys_read`, `keys_write`, `proven_tls_quic_*`). A changed handshake that completes means some byte reaches neither the transcript nor a check. Not covered here: an independent peer (the private check runs aioquic's TLS engine against this one in both roles, secret by secret); packet protection of these bytes and the QUIC transport (RFC-0017 Q-2).

### `tests/test_unit_tls_net` - TLS over sockets: the transport, HTTPS and WebSocket

Intent: verify the TLS engine carried by real connections on the loopback interface: the transport wrapper by itself, then the HTTP client and server with TLS in both handler models.

Sub-checks:

- The transport wrapper: a client and a server handshake over a socket with the server verified by its IP address; 1 to 150,000 bytes echoed intact; a read with nothing to read ends at its deadline; a close seen by the peer as `PROVEN_ERR_EOF`; a connection cut without a TLS close seen as `PROVEN_ERR_RESET`; another server name is `PROVEN_ERR_NAME_MISMATCH` and the server's handshake ends with the alert; a handshake nobody answers ends at its deadline; `proven_tls_transport_conn` on a TLS and on a plain transport.
- The client's session cache from four threads at once (RFC-0027): 1,200 sessions kept and read back under one configuration, each whole or already put out by another - and, under ThreadSanitizer, no race (reading whether the entries exist outside the flag was one, and is reported when planted).
- 0-RTT over HTTPS, the blocking client and server (RFC-0027), both TLS configurations with `early_data`, no connection kept: a first GET makes a full handshake; the next one goes with its ClientHello and the handler sees `proven_http_exchange_early`; a POST waits for the handshake; a handler's 425 to an early GET has it sent again on a new connection, not early, and answered; with the server's register made full, a request refused as early data is sent again under the handshake's keys and answered once; a client without `early_data` and a server without it have nothing go early. Four planted breaks (the transport not sending a refused copy again, the exchange never marked early, no 425 retry, the server never taking early data) each fail one of these.
- HTTPS, with handlers on the loop's thread and again on workers: three GETs over one kept connection; a 200,000-byte request body and a 300,000-byte response body; a `wss://` connection with a text and a 70,000-byte binary message echoed and a clean close; two pipelined requests in one TLS record both answered; a client that connects and says nothing does not delay another request and is closed after the head timeout; a plain `http://` request to the TLS port fails and reaches no handler; an `https://` URL on a client with no wrap is still `PROVEN_ERR_UNSUPPORTED`; a server whose CA the client does not hold is `PROVEN_ERR_UNTRUSTED` with nothing sent.

- TLS 1.2 over sockets: the transport-wrapper cases and the HTTPS and `wss` cases (handlers on workers) once more, with a client configuration limited to TLS 1.2.
- An RSA key signing on several threads: twenty-four in-memory handshakes against one server configuration with a 2048-bit RSA key, from four threads at once, all complete and are verified by their clients - the key's blinding pair is shared and replaced by every signature; and a page is fetched over HTTPS from a server with that key.

Failure tip: inspect `net/src/tls_transport.c` and the `tls` branches of `net/src/http_server.c`. This test uses the wall clock (its certificates, issued at start by `tests/test_unit_tls_pki.h`, are valid 2026 to 2036) and the operating system's random source. Not covered: client certificates through the HTTP server, and resumption through the transport wrapper (both are engine paths `test_unit_tls` covers).

### `tests/test_unit_stop_watch` - a stop request

RFC-0062's `stop.h`, on the loop's default backend and on the selector.

Sub-checks:

- Told: each kind from this thread and another, on the loop's thread and not where it was asked; a second watch is BUSY; a thousand at once; a request that waits when the watch is destroyed is not the next one's.
- Destroyed inside `fn` with more waiting: told once. Arguments.
- Put back (POSIX): the default, the program's handler, an ignored signal (which stays ignored), what the program put there since; a kind not asked for is not touched.
- A child of `fork` does not reach this loop (POSIX); a `read` the signal came into goes on.

Failure tip: inspect `net/src/stop.c` and `net/platform/proven_sys_stop.c`.

### `tests/test_unit_locale` - locales

RFC-0065's `locale.h`, and RFC-0066's plurals, messages, lists and relative times. Run under TSan too. What all 657 locales write was compared with ICU outside the suite, on the data of the CLDR ICU has.

Sub-checks:

- Ready locales: dates, times, money, percent, digits read back, names, weeks, hours, currencies.
- Refusals: every room too small, arguments, a calendar's day without an answer.
- Sources and tags: a list, all, one and then the other; case, parents, scripts, default regions, `exact`, what is no tag.
- The factory: options, the tag's `-u-` part, what cannot be had, no memory, and an object whose source is wiped.
- Other calendars in their languages: Hebrew leap years and numerals, Chinese and Korean leap months and days, eras; every month in eight languages.
- A file: read, outlived, cut at every byte, every byte changed to five values and what is taken used.
- A file of format 1: read; dates as before, plurals, lists and relative times `UNSUPPORTED`; format 1 with a later string refused.
- Plurals: forms of 40 numbers as written in 15 languages (1 and 1.0, exponents, Portuguese by region), 16 texts that are no number, whole numbers to `INT64_MIN`, ranges and a pair not listed, the forms a language has.
- Lists: three kinds and widths, Korean, Spanish y/e (not before "hie") and o/u (before "11"), Hebrew vav, one and none, every room too small.
- Relative times: words and numbers, forms in Russian, Arabic digits, `INT64_MIN`, every room too small.
- Messages: plural with `=n` and offset, selectordinal, select, `#` only directly in a plural, quoting in and out of one, eight levels deep and not nine, decimals as given, integer (half to even) and percent, dates, times and money, kinds that do not fit, arguments by name and place, 20 malformed patterns refused at their offset whatever the arguments, every room too small.
- In a line of text, two places; four threads with two locales; a digest of what every locale writes, ready and made, and one of RFC-0066's outputs apart.

Failure tip: inspect `locale/src/locale*.c`; the data is `scripts/generate_locale_data.py`'s.

### `tests/test_unit_collation` - collation

RFC-0067's `collation.h`: text in a language's order. CLDR's conformance files (about 420,000 lines) and every tailoring CLDR and ICU have, under each option, were compared outside the suite: with ICU on the data of the CLDR ICU has.

Sub-checks:

- The root: every 200th line of CLDR's `CollationTest_CLDR_NON_IGNORABLE.txt` and `_SHIFTED.txt`, each against the one before by the weights the file states, keys too; letters, then accents, then case; canonically equivalent text (decomposed, marks in another order, Hangul syllables and jamo) equal; a NULL collator.
- Tailorings: Swedish, Spanish, Lithuanian, Korean (hanja by reading, Hangul first), Japanese (kana equal at three levels, Latin, kana, kanji), Chinese by pinyin and in Taiwan by strokes, Danish (upper case first), French in Canada (accents from the end), Thai (punctuation passed over, and not when told); `NOT_FOUND` for a language whose tailoring was not given, `nb` taking `no`'s, a script and region, extensions, an unknown tag.
- Options: the four strengths, punctuation passed over, numbers by value (leading zeros, digits of other scripts), case first over the language's; options out of range refused.
- Keys and text that is not: a key ends in 0; every room too small gives the size needed; measuring with no buffer; malformed UTF-8 as U+FFFD per maximal subpart; empty, NULL and what weighs nothing; ten thousand combining marks; the sign of `memcmp` of keys equal to every comparison of 17 strings under six options and three collators.

Failure tip: inspect `locale/src/collation.c`; the tables are `scripts/generate_collation_data.py`'s.

### `tests/test_unit_regex` - regular expressions

RFC-0075 phases 1 and 2 (`regex.h`): patterns compiled once, run by a Pike VM in time linear in the text when there are no back references, and by a step- and memory-bounded backtracking executor when back references are present. The meaning is that of the owner's editor prov (plus `PROVEN_REGEX_UNICODE_LINES` for LF, CR, CRLF, U+0085, U+2028 and U+2029); phase 1 was also compared outside the suite with prov's own engine on 500,000 random cases (every span and group equal).

Sub-checks:

- Spec vectors written by hand: alternation and repetition priorities, empty loops (`(|a)*` against `(|a)+`), counted repetition, classes of code points, the dot and lines (`PROVEN_REGEX_UNICODE_LINES` included), anchors, `\b`, case, escapes and `\Q...\E`, one-character look-around, `\zs \ze`, back references `\1`..`\9` (case folding, uncaptured/self-referential/empty-loop cases), malformed text as U+FFFD per maximal subpart, the anchored forms.
- Malformed patterns refused with the documented error and offset (unknown back-reference groups included); every limit (groups, nesting, branches, pattern length, instructions, scratch per pattern, a caller's scratch, backtracking stack limit, steps, ReDoS bounds); arguments; positions inside a character refused.
- `next` walks every match once, empty ones included, and ends.
- Random patterns against two references written in the test and the second executor: a back-tracker over the syntax tree (patterns where no unbounded repetition can match empty), a depth-first search over the same tree compiled again to prov's program shape, and `regex_back.c` directly on every backref-free program (with and without `PROVEN_REGEX_UNICODE_LINES`); every span of every group, in all three search forms.
- Random bytes, malformed ones included: positions inside a character refused, the dot covers one unit, the character before a position is the unit forward decoding ends there, an empty match steps one unit.
- Each allocation in turn fails (both Pike VM and backtracking stack growth): `NOMEM`, nothing left allocated; four threads share one compiled pattern (both executors).

Failure tip: inspect `regex/src/regex_compile.c` (meaning), `regex/src/regex_pike.c` (Pike VM) and `regex/src/regex_back.c` (backtracker).

### `tests/test_unit_luapat` - Lua 5.4 string patterns

Intent: verify `proven/luapat.h` (RFC-0075 phases 3 and 4): full Lua 5.4 byte-oriented pattern syntax, eager pattern and `gsub` template validation, 0-based byte offsets, `gmatch`-style iteration (`^` as literal, `lastmatch` empty-match skip), atomic `gsub` and callback rollback, OOM rollback via `proven_alloc_check`, and safety bounds (`max_steps`, `PROVEN_LUAPAT_DEPTH_MAX = 200`, `PROVEN_LUAPAT_CAPTURES_MAX = 32`). Differential parity against `liblua5.4.so.0` (15,037 cases) is checked by `ops/checks/luapat-lua-diff/run.sh`.

Sub-checks:

- Pattern validation: accepts balanced captures, classes, `%bxy`, `%f[set]`, `%1`..`%9`, and rejects malformed escapes, unclosed `[...]`/`(...)`, invalid back references (`PROVEN_ERR_INVALID_FORMAT`), and >32 captures (`PROVEN_ERR_LIMIT`).
- Character classes, sets (`[]a]`, `[^]a]`, inverted ranges), `%bxy`, `%f[set]` (NUL boundaries), `%1`..`%9` back references, and `()` 0-based position captures.
- `proven_luapat_find` leading `^` anchor and trailing `$` anchor (`($)` literal), `init > s.size`.
- `proven_luapat_iter_init`/`proven_luapat_iter_next` (`gmatch`): leading `^` treated literally, empty `lastmatch` skip rule.
- `proven_luapat_gsub` / `proven_luapat_gsub_fn`: `%0`/`%1` with 0 captures, `()` 0-based decimal offset formatting, `max_repl`, `keep_original`, atomic callback error and OOM rollback.
- An empty view without a pointer as subject, pattern or replacement answers as `""` does (find, iteration, `gsub`).
- Bounds and argument validation: backtracking step limit and nesting >200 (`PROVEN_ERR_LIMIT`), invalid pointer/length arguments (`PROVEN_ERR_INVALID_ARG`).

Failure tip: inspect `fmt/src/luapat.c` and run `sh ops/checks/luapat-lua-diff/run.sh`.

### `tests/test_unit_loop` - the event loop

Intent: verify the loop of `loop.h` by itself - timers, functions posted from other threads, stopping, the scratch buffer - before anything is built on it. Its operations on sockets are `tests/test_unit_loop_ops`'s.

Sub-checks:

- Timers: nothing fires before its time; three fire in the order of their times and a cancelled one never does; cancelling twice is harmless; a fired timer is no longer set; a timer cancelled by another that was due with it does not fire; a timer that sets itself again from its callback repeats; a timer set again waits for its new time and fires once with what it was last given; five timers that came due while the loop was not polled fire together in the order of their times; with a clock the test moves, timers at 10, 20, 40 and 100 seconds - beyond one turn of the 16.4-second wheel - each fire once, in order, none before its time and each within one step of it, all four fire in one round after a jump of 200 seconds and none twice, and a far timer that was cancelled never fires; a thousand timers set at once, spread over 300 ms, each fire once and none early.
- Precision (RFC-0019 T-1, v0.70.0): a 3 ms timer, five times, never fires before 3 ms and on POSIX fires within 12 ms at least four times in five (the wheel alone fired it 16 to 32 ms late; Windows checks only "not early"); two timers in one 16 ms slot, set earliest first and both due by the time the loop looks, fire earliest first. A timer 16,385 ms away - a whole turn of the wheel, landing in the slot it stands in - and one 32,769 ms away (two turns) do not wake the loop: at most ten returns in 200 ms of polling with a 50 ms deadline.
- Posts: five functions posted from the loop's thread run in the order posted; two other threads post a hundred each, and all two hundred run on the loop's thread, each thread's hundred in the order that thread posted them; no function and no loop are `PROVEN_ERR_INVALID_ARG`.
- Stopping: `proven_loop_stop` from a posted function and from another thread makes `proven_loop_run` return `PROVEN_OK`; a loop with nothing to do sleeps until then.
- Backends (RFC-0029): `proven_loop_backend` of a default loop is the completion port on Windows and the selector or io_uring elsewhere, never `AUTO`; an unknown backend is `PROVEN_ERR_INVALID_ARG`; no options is `proven_loop_create`; each of selector, io_uring and completion port is made and polled once or refused with `PROVEN_ERR_UNSUPPORTED` and nothing made, at least one is made everywhere, io_uring is refused off Linux; a null loop answers too.
- `proven_loop_destroy` with a due timer set and an accept in flight calls neither; null is accepted.
- "After this round", an internal hook: asked for between rounds it runs first in the next poll, before a timer that was due, in the order asked and once however often asked; one asked for from inside another runs in the same poll; one cancelled by another before its turn does not run; one that asks for itself each time does not keep a poll, and a poll that could sleep does not while one waits; one left waiting when its loop is destroyed is not run.

Failure tip: inspect `net/src/loop.c` - `loop_timers_advance` for the wheel, `loop_run_tasks` for posts, `proven_loop_poll` for the order of one round. A timer that fires early is a defect; one that fires late on a loaded machine is not.

### `tests/test_unit_loop_ops` - the event loop's operations

Intent: verify the operations of `loop.h` that complete (RFC-0025) - receives, sends, accepts and connects - on the system's default loop, again on one over the poll kind, and a third time on io_uring where the system lets the process have it (RFC-0029; left out, with a note, where it is refused); on Windows the first two are its completion port. Every callback fails the test if it is called from inside the call that started its operation.

Sub-checks:

- Size: a `proven_loop_sock_t` is 72 bytes (80 on Linux, 120 on Windows).
- Receives: a zero-byte receive is not answered inside the call, waits while nothing is sent, is answered once with `PROVEN_OK` and nothing taken when data arrives and not again while the data stays unread; a second receive in flight is `PROVEN_ERR_BUSY`; a receive into a buffer brings what arrived; a cancelled receive is answered once with `PROVEN_ERR_CANCELLED`, and cancelling with nothing in flight is harmless; after the far end closes, a receive into a buffer is `PROVEN_ERR_EOF` and a zero-byte one is answered; no receive after close (`PROVEN_ERR_INVALID_STATE`).
- Sends: a small send goes straight to the socket (on io_uring it is taken, waits for the loop, and is handed to the ring in its next round - RFC-0030 D-3); a wait that is already true is answered from the loop; three MiB sent to a far end that reads less per turn than is sent arrive whole and in order, a send was refused with `PROVEN_ERR_AGAIN`, `writable` came when the bytes waiting were down to what was asked, the loop never held more than its limit plus one send, and nothing after; bytes written in place (`proven_loop_reserve_`, `proven_loop_commit_`) and a send behind them arrive in order; several pieces given at once (`proven_loop_sendv_`), small ones and ones of 3,000 bytes, arrive in order; no reservation larger than a chunk; no send or wait after close.
- UDP (internal, for HTTP/3): a receive into a buffer is not answered inside the call, a second in flight is `PROVEN_ERR_BUSY`, it waits while nothing is sent; five datagrams sent at once are answered five times - the first by the receive, the rest by receives armed again from inside - from the sender's address; a send wait is answered from the loop; closed with a receive in flight, the receive is answered `PROVEN_ERR_CANCELLED` and then `closed`; no receive after.
- Pieces cut by the socket (a test-only cap on what one send offers, `proven_net_write_cap_for_test_`): three 500-byte pieces put together and cut at 700 bytes leave 800 held, and the 700 that arrive are the first 700; kept open, the rest follows from the right byte, with three 1,500-byte pieces behind it; three 1,500-byte pieces in one gather write cut at 2,500 leave 2,000 held and arrive whole and in order. Not on io_uring, where no send goes to the socket first.
- A send that holds a bounded part (`proven_loop_send_some_`, the drivers' offer): 3,000 bytes cut at 700 with a bound of 1,000 take 1,700 and hold 1,000, the other 1,300 left to the caller without an error (on io_uring the bound is taken and held); behind held bytes only the bound is taken; the rest then, and everything arrives once and in order with nothing held after; with nothing waiting and a socket that takes it all, 3,000 bytes go in one write with a bound of 0 (on io_uring a bound of 0 takes nothing).
- Close and failure: close with a receive, a wait and bytes in flight answers nothing inside the call, then the receive and the wait with `PROVEN_ERR_CANCELLED` once each and `closed` last, once though close was called twice, with what waited dropped; a far end that closes with bytes unread makes the loop's send fail, answered once through `writable` with no wait asked, and every later send returns that failure and takes nothing.
- Accepts and connects: an accept is not answered inside the call; a second in flight is `PROVEN_ERR_BUSY`; three connections are each answered once, re-armed from inside the function; a cancelled accept is answered once with `PROVEN_ERR_CANCELLED` from the loop; a connect through the loop is answered `PROVEN_OK`, refuses a receive before then, and carries bytes; a connect to a port with no listener is answered `PROVEN_ERR_REFUSED`, or refused at once with nothing to close.
- Unix-domain sockets (passed over, with a note, where the family cannot be opened): two connections to a path are accepted by the loop, re-armed from inside (on Windows, AcceptEx from the family's own provider); the accepted socket, attached, receives what the client wrote, sends back through the loop, and is answered `PROVEN_ERR_EOF` when the client leaves; a connect through the loop to the path is answered `PROVEN_OK` and carries bytes.
- Batched datagrams (internal, for HTTP/3): batches of one datagram size (1, 2, 44 and 44 plus a shorter one of 1,452 bytes; 53 of 1,200 plus one byte; 64 and 63 plus one of 60) sent in one call where the platform can, to a socket with URO (Windows) or GRO (Linux) asked for, are received through the loop - on Windows an overlapped `WSARecvMsg` - and arrive whole, in order and each of its size; again with the one-at-a-time way forced. A receive that held several datagrams and lost its segment size would arrive as one datagram of their sum and fail the check. How many receives held several is printed, not asserted.
- Reads (`proven_loop_read`, RFC-0030), on a loop whose io_uring pool is four buffers of 1 KiB (`ring_buffers` 3 is rounded up to 4; more than 32,768 buffers or buffers over 64 KiB are `PROVEN_ERR_INVALID_ARG`): what arrived is read, then `PROVEN_ERR_TIMEOUT`; 3,000 bytes read 700 at a time arrive whole and in order; a socket answered and then left unread while 20,000 bytes arrive holds four buffers on the ring - the whole pool - and no more, while another socket waiting then is still answered and reads its bytes from the socket itself; the 20,000 are then read whole and in order, the pool's first; a receive into four bytes on such a socket takes the first four, the next the other two; a cancelled receive is `PROVEN_ERR_CANCELLED` and the bytes after it come; the last bytes, then `PROVEN_ERR_EOF`; a socket closed while it holds buffers gives them back (the ring's count of held buffers goes to 0), and a fill of the whole pool after that comes whole; a socket read and asked again from inside `received` while 40 writes of 8 KiB arrive (on the ring the receive runs out of the four buffers and ends again and again) gets every byte in order, holds no buffer once closed, and its far end then sees the end - nothing holds the socket open; no read after close. The same calls run on the default and poll loops, where they read the socket.
- A loop destroyed with a receive and bytes in flight calls nothing (and the sanitizer runs find no leak).
- ECN (RFC-0035): batches sent marked none, ECT(0) and ECT(1) in turn reach `received` with the mark sent or none, never another; on Linux, where loopback keeps the mark, the loop's receives report it, in both the platform's way and the one-at-a-time way.

Failure tip: inspect `net/src/loop.c` - `loop_run_done` and `sock_deliver` for delivery, `sock_flush` for sends, `sock_event` and `acc_event` for what the selector reports. The completion port - Windows', and io_uring's on Linux - is `loop_report` and the functions it calls (`sock_ms_done` for the multishot receive; the pool is `proven_sys_net_port_pool` and `proven_sys_net_ov_read` in `net/platform/proven_sys_net_port.c`); io_uring runs only where the kernel allows it (5.19 or later, not refused by a seccomp filter or `io_uring_disabled`), and a build with `-DPROVEN_LOOP_AUTO_URING_` makes every default loop of the suite a ring, which is how the event servers' and clients' tests are run on it. Not covered here: the kqueue path.

### `tests/test_unit_http_event` - the event-driven HTTP server

Intent: verify the server of `http_event.h` over the loopback interface, plain and again over TLS, through every outcome an exchange can have, and measure what an idle connection holds.

Sub-checks:

- Configuration: no `on_request`, no loop, a TLS configuration with no certificate, and (v0.78.0) one that names RSA key exchange are each `PROVEN_ERR_INVALID_ARG`.
- Answers: at once; later from a timer; later from a worker thread through `proven_loop_post`; 204 and `HEAD` without a body; a header the server writes itself refused with `PROVEN_ERR_INVALID_ARG`; kept connections; HTTP/1.0; pipelined requests served in order; a head in three pieces, the first request whole in the second piece with most of another behind it - what the server already held is moved to the front of its buffer, and the second request's Content-Length and twelve-byte body arrive whole (a byte lost in that move fails it).
- Bodies and backpressure: an upload delivered in pieces; a handler that pauses the body and resumes it from a timer still receives every byte; a 16 MB download to a client that reads nothing until a write has been refused arrives intact, was resumed through `on_writable`, and never held more than the output limit and one piece; 3 MB sent chunked; `Expect: 100-continue`; a response sent before the body arrived.
- Refusals: 400, 413, 431, 501 and 505 each with a close; bad chunk framing and a body shorter than its `Content-Length` end the exchange with an error.
- Leaving: a client that disappears during a response ends the exchange with an error; `proven_http_stream_abort` closes with nothing sent and `on_done(PROVEN_ERR_RESET)`; half a request head gets 408 after the head timeout; destroying the server under an unanswered request ends it with `PROVEN_ERR_RESET`.
- Every case above over plain HTTP, over TLS, and a third time with clients limited to TLS 1.2.
- Accounting: `on_done` was called exactly once for every `on_request`; many connections that have each made a request stay open and close when their clients do.
- Memory: three hundred idle plain connections hold less than 512 bytes of heap each (488 measured on x86-64 Linux; less than 576 on Windows, where the loop's socket holds an OVERLAPPED), and everything is given back when they close and when the server is destroyed. Forty idle TLS connections, counted with the server's and its TLS configuration's allocator and the loop on its own thread, hold less than 2 KiB each - the connection and the engine together (the TLS target since v0.78.0); after 1.2 seconds more, quiet, under 1,216 bytes each with their record keys compacted (1,144 measured on x86-64 Linux, 1,184 on Windows x86-64; the bound was 1,152 before v0.133.0 kept the exporter's 48-byte secret) and each answers another request - and give everything back.
- The idle timeout: an answered connection that then says nothing is closed by the server after `idle_timeout_ms`, not before.
- The blocking client's `expect_continue` against this server, plain and over both TLS versions: a 300,000-byte upload goes on the server's `100` and arrives whole, well inside the thirty seconds the client would otherwise wait.
- The linger time: a connection answered with `Connection: close` is let go 1300 ms after the answer when `linger_ms` says so, not after the default second.
- The graceful end (`proven_http_event_server_shutdown`, 1.5 s): with four connections open - answered and idle, a request answered after 300 ms, half a request head, a request nobody answers - the idle one is closed at once, a new connection is refused, a second shutdown and listening again are `PROVEN_ERR_INVALID_STATE`, the request in progress and the one whose head was arriving are answered in full with `Connection: close`, and at the deadline the unanswered one is ended without an answer; `on_drained` once with `PROVEN_ERR_TIMEOUT`, three exchanges ending well and one cut. With nothing open, `on_drained` is called on the next round with `PROVEN_OK`, not inside the call; a slow request that finishes in time ends it with `PROVEN_OK`; a response whose head went out before the shutdown, keeping the connection, and whose body ends after it, ends its connection rather than keeping it, and the shutdown is over with `PROVEN_OK` well before its 10 s deadline. After `proven_http_event_server_stop_listening` alone, an HTTP/1.1 response on an open connection says `Connection: close` and the connection ends.
- A handler that answers another connection (since v0.109.0): B sends two requests at once and the first is held; A's handler answers it. A's own `X-Who` reads `A` before and after, B's second request is read and handled after A's handler has returned - not inside it - and B has both answers. Up to v0.108.0 A read `B-second` after answering.

Failure tip: inspect `net/src/http_event.c` - `ev_process` for input, `ev_flush` and `ev_progress` for output and what follows it, `ev_arm` for which timer is running, `ev_finish` for the end of an exchange. The backpressure case waits for a refusal rather than for a fixed time; a failure there that prints `download: got N of M` is a stalled response, which is a lost wake-up in `proven_http_stream_write` or `ev_progress`.

### `tests/test_unit_http_event_h2` - the event-driven HTTP server, speaking HTTP/2

Intent: verify that the event-driven server with `http2` on serves HTTP/2 through the callbacks and stream calls an HTTP/1.1 handler uses, unchanged; that the protocol is chosen correctly per connection; and that each limit and timeout means on HTTP/2 what the configuration says. The client is this library's HTTP/2 connection (`proven_h2_conn_t`) with a socket moved through it; the server runs on a loop thread.

Sub-checks:

- Making a server: `http2` over a TLS configuration that does not offer `h2`, and a TLS configuration that offers `h2` without `http2`, are both `PROVEN_ERR_INVALID_ARG`.
- The cases, run in the clear (prior knowledge), over TLS 1.3 and over TLS 1.2 (ALPN): a request answered with `content-length` and `date` and without `Keep-Alive`; the handler told the protocol is 2 and given one `Host` field; 404; HEAD with the length and no body; a response head the server will not send (`Content-Length` from the handler) refused to the handler, which then sends another; the sign of a body a handler reads (none for a request with no body, `Transfer-Encoding: chunked` for a body HTTP/2 sends with no length, `Content-Length` left as it is); bodies of 0, 1 and 300,000 bytes of known length and 200,000 of unknown length, with writes refused and resumed; a streamed and a whole response compressed with gzip; request bodies of six sizes to 200,000 bytes echoed; sixty requests in flight together; a paused request whose 50,000-byte body reaches the handler only on resume; an aborted exchange and a response that ends short of its promised length, each a reset stream with the connection alive; a client that consumes nothing sent at most one window and the handler not told again and again that it may write; a client's reset reported to the handler; every `on_request` matched by exactly one `on_done`; all of it on one connection. A second client closes its sending side with its answer not yet ready and still receives all of it. The server stops listening: the response in progress finishes, GOAWAY arrives, the connection ends with `NO_ERROR` and the server lets go of it.
- Both protocols on one listener, in the clear and over TLS: the blocking HTTP/1.1 client (offering no ALPN) is answered and its handler told the protocol is 1 - a POST among the requests, whose first letter is the preface's - while an HTTP/2 client on the same port is told 2.
- Limits: at a limit of three streams the client's engine refuses a fourth itself; a body of exactly `max_body_bytes` is taken and one byte more is 413, sent while the body is still arriving; a body announced as too large is 413 before the handler is called; more fields than `max_headers` is 431 and exactly as many is served; a request whose `host` and `:authority` disagree is reset with `PROTOCOL_ERROR`; none of these ends the connection.
- `max_concurrent_streams` changed while the server runs (v0.79.0): with 20 configured and ten requests with the handler, `proven_http_event_server_set_max_streams(2)` reaches the client - it may begin none more - and the ten running are not reset; once they are given up it may have two open and not three. A connection made afterwards is told 2 in its first settings. 0 and 21 are `PROVEN_ERR_INVALID_ARG`. Raised back to 20, both clients may begin a third request and it is answered; neither connection is ended.
- The window changed while the server runs (`proven_http_event_server_set_window`, v0.82.0): with 300,000 configured, lowered to 50,000 - a connection open before and one made after are each sent exactly 50,000 for a paused request; raised again, a third connection is sent 300,000. With the growing default, lowered to 20,000 - 20,000 each; raised to 70,000, a new connection is sent 65,535 (a ceiling does not enlarge a window). No connection is ended. 0, more than 2^31-1 and no server are `PROVEN_ERR_INVALID_ARG`.
- A client that does not read, in the clear and over TLS, with windows of a gigabyte: the server holds between 30,000 and 100,000 bytes for it - about `max_buffered_output` - and when it reads, all twenty megabytes arrive in order; two more large responses side by side arrive whole, and `on_writable` is never called from inside the handler's own write.
- Time: a request whose body stops arriving is reset after `body_timeout_ms` and its handler told `PROVEN_ERR_TIMEOUT`, with the connection alive; a stalled request beside one that keeps sending is reset by its own silence, and the busy one is left alone; with nothing open the server says goodbye after `idle_timeout_ms`; a client that connects and asks for nothing is dropped after `head_timeout_ms`.
- Whole-body responses: a hundred requests in one write to a server whose `max_buffered_output` of 600 bytes is less than their heads, in the clear and over TLS, are all answered whole and none is reset; and a hundred responses of 300,000 bytes each, to a client whose windows hold them all and which is not reading yet, arrive whole with none reset - the socket fills, the engine's output stays full, and the responses behind still begin.
- What an idle connection holds: two hundred HTTP/2 connections that each made one small request hold under 3 KiB each (2,368 bytes measured) with the default header tables and under 2 KiB with `http2_no_header_table` (under 2,112 bytes on Windows, where the loop's socket is larger), with one buffer for reading header lists shared by all; closed, everything is returned.
- The end: a server destroyed with five exchanges open tells each handler once, with `PROVEN_ERR_RESET`.
- TLS that HTTP/2 may not use (RFC 9113, section 9.2): a client that offers one CBC suite of TLS 1.2 and "h2" - the server ends the connection with `INADEQUATE_SECURITY` and the request reaches no handler; the same configurations with an AEAD suite are served.
- Turns: a client whose windows are a gigabyte asks for sixteen megabytes and, with it, forty-eight, and reads nothing for 300 ms, so that the server's own output bound is what limits it: the first arrives whole while the second is under way. `http2_window_bytes`: above 2^31-1 refused; a paused request is sent 65,535 bytes by default and 300,000 with the setting, and then no more.
- A full socket: a client whose windows allow everything asks for a hundred answers of 400,000 bytes and reads nothing for half a second - the server stops taking requests when its output is full (fewer than the hundred are taken), and when the client reads all hundred arrive whole, none reset; and sixty answers begun from a timer when the socket is already full, each with a head of some two hundred bytes, arrive whole as well. In the clear and over TLS.
- A flush over HTTP/2: a compressed response written and flushed from a timer, the rest held back until the test says go - more than the gzip header reaches the client while the stream is still open, and the rest follows; a flush before the response is refused and a second one does nothing.
- The graceful end over HTTP/2: a 300,000-byte response under way and a request nobody answers; the response arrives whole, the client is told goodbye, and at the 1.5 s deadline the connection is ended - `on_drained` once with `PROVEN_ERR_TIMEOUT`, one exchange done and one cut. With only the response, the connection ends with `NO_ERROR` when its stream has and `on_drained` says `PROVEN_OK`. An HTTP/2 connection with nothing open is told goodbye and ends with `NO_ERROR` at once; `on_drained` says `PROVEN_OK`, not at its 10 s deadline.
- WebSocket over HTTP/2 (RFC 8441), the test as an HTTP/2 client writing masked frames on a stream: a server without `http2_websocket` refuses the stream with PROTOCOL_ERROR; with it the handler that accepts WebSocket over HTTP/1.1 answers 200, is shown no `transfer-encoding`, and the stream outlives a 300 ms body timeout; text, binary and a 200,000-byte message (through windows of 16 KiB and 64 KiB) come back; the close handshake with 1000, then END_STREAM from each side and `on_closed` once; `permessage-deflate` agreed and a compressed answer that inflates to the message, then the same message again, compressed against the first (takeover over HTTP/2, read with one kept decompressor); a reset is 1006 and `PROVEN_ERR_RESET`; four tunnels a handler refuses with 404, each with 20,000 bytes sent before the answer, end as requests do (RST_STREAM with NO_ERROR after the answer) and give their bytes back to the connection; a client that ends its side with no close frame is 1006 and `PROVEN_ERR_RESET`, and the server ends its side; a server that pushes 200 messages faster than the client reads is refused and resumed through `on_writable`, all in order; WebSocket over HTTP/1.1 to the same server and handler; a shutdown closes an HTTP/2 WebSocket with 1001, the connection ends and `on_drained` says `PROVEN_OK`.

Failure tip: inspect `net/src/http_event_h2.c` - `d_request` and `d_body` for what arrives, `s_head` and `s_push` for what leaves, `d_pump` for the round and for when `on_writable` may be called, `d_arm` and `h2_on_timer` for time. Which protocol a connection speaks is decided in `ev_process` in `net/src/http_event.c`; `proven_http_event_raw_offer_` there is what writes.
- A body the handler lends (RFC-0053 phase 2, `proven_http_stream_respond_borrowed`), in the clear (lent) and over TLS (copied): 3 MB to a client that reads nothing for 200 ms - no on_done until it reads, then every byte the pattern and one on_done with `PROVEN_OK`; eight at once, lent 700,000-byte bodies between copied 300,000-byte ones; a 20 MB one reset by the client after 100,000 bytes and one whose connection the client closes - each gets its on_done once, and the connection that was reset goes on. The handler overwrites the body and frees it in on_done, so a byte sent after it would break the pattern (and under ASan be a report); with the wait for the engine removed, the first check fails.

### `tests/test_unit_http_event_priority` - HTTP priorities in the event-driven server

Intent: verify that the event-driven server reads what RFC 9218 lets a client say of a response's priority, and sends the responses on an HTTP/2 connection in the order it describes. The client is this library's HTTP/2 engine. So that the order is the server's choice and not that of arrival, a response the size of the connection's window goes first and is not taken; the batch is answered behind it, inside one callback; and then the window opens.

Sub-checks:

- The value: a table of texts - the two parameters in every form, unknown parameters of every type, values out of range or of another type (the default), and texts that do not parse (nothing said); two fields are one list.
- The frame, at the engine, whole and a byte at a time: taken for an idle stream; PROTOCOL_ERROR on a stream of its own, naming stream 0, or naming a push stream; FRAME_SIZE_ERROR under four bytes; the newest kept, and given once; a value of 256 bytes read and one of 257 passed over; as many idle streams as may be open can be named and one more is PROTOCOL_ERROR, once the settings are acknowledged; at most 256 kept. A client that receives the frame ends the connection; a plain `h2.h` server skips it.
- The first SETTINGS says `NO_RFC7540_PRIORITIES`, and does not with `no_priorities`.
- The order, for responses given whole, lent, and written until refused: by urgency, one ending before a less urgent one begins; one after another by stream when nothing was said, though answered backwards; by turns when incremental, none more than a turn (64 KiB) behind; both kinds at one urgency by turns; an answer given from another's `on_done` does not go before what is more urgent; a stream whose own window is shut holds up nobody.
- Changed on the way: a frame before the request, over the request's field; frames after it, the last that parses; one that comes when the response is half sent; the handler's choice over all of them.
- A WebSocket has its turns while a response at `u=0` is sent.
- Two hundred rounds of up to 31 random responses (sizes, priorities, windows from 100 bytes, output bounds of 64 and 2 KiB, compressed ones among them): every response arrives whole, so every refused write was followed by `on_writable`, and never from inside a call of the handler's.
- `no_priorities`: equal turns whatever is asked, and that is what the handler reads.

- Turns cut short: the order again with output bounds that are no whole number of turns; the shares stay equal in bytes.
- What the system holds: eight responses of 1,000,000 bytes and an urgent one answered at once, with no window in the way; less than a megabyte of the others is ahead of the urgent one (Linux; elsewhere the figure is only shown). In one run 1.5 MB was without the option and 0.3 MB with it.

Failure tip: inspect `d_next` and `s_outranked` in `net/src/http_event_h2.c` for the order, `h2c_prio_id` and `h2c_prio_text` in `net/src/h2_conn.c` for the frame, and `net/src/http_priority.c` for the value.

### `tests/test_unit_http_event_priority_h3` - HTTP priorities over HTTP/3

Intent: verify that the event-driven server sends the responses on an HTTP/3 connection in the order RFC 9218 describes. The client is this library's QUIC and HTTP/3 engines on a UDP socket over real loopback. As in the HTTP/2 test, a response the size of the connection's window goes first and is not taken, the batch is answered behind it, and then the window opens.

Sub-checks:

- What had come of a less urgent response when a more urgent one ended is bounded. A lost datagram raises it with no fault in the order, so a batch over the bound is asked for again, three times in all.
- The order, for responses given whole and written until refused: by urgency; one after another by stream when nothing was said; by turns when incremental, none left far behind, and one that comes late not given the line to itself; both kinds at one urgency by turns; a stream whose own window is shut holds up nobody.
- Changed on the way: PRIORITY_UPDATE before the request, after it, and for a response that is wholly in the engine already; the handler's choice over all of them.
- Responses given up: the one that waits for room is reset by the client, again and again, and the others still end.
- Rounds of random responses, every refused write followed by `on_writable`.
- `no_priorities`: equal turns whatever is asked.

Failure tip: inspect `d_round`, `s_ahead` and `s_took` in `net/src/http_event_h3.c`, `stream_next` and `stream_ahead` in `net/src/quic_conn.c`, and `prio_frame` in `net/src/h3_conn.c`. The frame's own rules are in `tests/test_unit_h3_conn`.

### `tests/test_unit_http_event_h3` - the event-driven HTTP server, speaking HTTP/3

Intent: verify that the event-driven server with `http3` on serves HTTP/3 (RFC 9114, over QUIC) through the callbacks and stream calls an HTTP/1.1 handler uses, unchanged, on a UDP socket beside each TCP listener; that each limit and timeout means on HTTP/3 what the configuration says; and that the TCP side says where HTTP/3 is. The client is this library's QUIC and HTTP/3 engines (`net/src/proven_internal_quic.h`, `proven_internal_h3.h`) on a UDP socket of the test's over real loopback; the server runs on a loop thread.

Sub-checks:

- Making a server: `http3` without TLS, over a TLS configuration that does not offer `h3`, a TLS configuration that offers `h3` to a server without `http3`, and `http3_window_bytes` above 2^31-1 are each `PROVEN_ERR_INVALID_ARG`. A listen whose UDP port is held by another socket fails and leaves its TCP port free (the port, 7100 to 9899, is below every system's default ephemeral range, so no other test running at the same time can be given it in between - before v0.77.1 it came from port 0 and failed twice in a parallel run); a listen holds UDP on the same port as TCP, and destroy lets it go.
- Twenty-nine requests on one connection: a whole response with `date` and its length and without the handler's `Keep-Alive`, and no `alt-svc` on HTTP/3 itself; the handler told the protocol is 3 and given one `Host` field; bodies of 0 to 3,000,000 bytes written in pieces under backpressure and of 5 to 400,000 given whole, each checked byte for byte; a body of unknown length, empty and of 250,000 bytes, sent with no length; a streamed body compressed with gzip and with zstd (the client weighing them alike), a whole one compressed, and one sent as it is to a client that accepts no coding; a request body of 200,000 bytes echoed and one of 3 MB counted; the sign of a body a handler reads (a length, `chunked` for one of unsaid length, none); an answer made later from a timer; HEAD with the length and no body; 404; a handler's abort and a body shorter than its length, each a reset stream; a field the server writes itself refused to the handler, which answers again; WebSocket refused on an HTTP/3 stream. `on_writable` is called and never from inside the handler's own write. Without `http3_retry` the server's first answer is its Initial. A request the client resets reaches its handler as `PROVEN_ERR_RESET`, and the next request is answered; so does an upload whose client resets only its sending side (RESET_STREAM without STOP_SENDING), at once rather than at the body timeout. Then three hundred requests on the connection, held by the client's engine to the server's hundred streams at once, each answered whole.
- A paused request: with `http3_window_bytes` of 64 KiB, 1 MB through that window unpaused; then a handler that pauses: the client cannot send its 1 MB while paused, the body arrives whole after the resume, and nothing reaches the handler while paused.
- Alt-Svc: an HTTP/1.1 and an HTTP/2 response over TLS name `h3` on the same port; a handler's own `Alt-Svc` is the one sent, over both.
- The protocol agreed is `h3` (v0.73.2): a QUIC client whose TLS offers `h2` before `h3`, to a server whose list has `h2` first, agrees `h3` and its request is answered.
- Limits: nine fields where eight are taken is 431; a length above `max_body_bytes` is 413, and a body of unsaid length that grows past it is 413 and the stream ended; the connection goes on. With `max_connections` of 1, one QUIC connection is counted and a second client's first packet is not answered.
- `max_concurrent_streams` changed while the server runs (v0.79.0): a connection allowed four requests, lowered to two - the four it was allowed are still begun and answered (QUIC credit is not taken back), and once they ended it may have two open at once, not four; a connection made afterwards is allowed two; raised back to four, each may begin a third at once, with two still open, and it is answered.
- The window changed while the server runs (`proven_http_event_server_set_window`, v0.82.0): with 300,000 configured and lowered to 50,000, a megabyte still passes on a connection open before, and once past the 300,000 promised at its handshake it is never granted more than 50,000 (and 1 KiB of framing) beyond what the handler has been given; a connection made after is promised 50,000 on the stream and the connection, where a paused request is held; raised again, a third is promised 300,000.
- Time: a connection that asks nothing is closed after `head_timeout_ms` with H3_NO_ERROR; one with nothing open is told goodbye and closed after `idle_timeout_ms`; a request whose body stops is reset after `body_timeout_ms` and its handler told `PROVEN_ERR_TIMEOUT`, and so is one beside a download that keeps its connection busy - packets far more often than the loop's 16 ms tick - within a second, while the download goes on (before every round looked at the server's times, such a connection's timer was moved on for ever); a client that stops reading a 5 MB response is let go after `write_timeout_ms`, the handler told `PROVEN_ERR_TIMEOUT`.
- Goodbye: the server stops listening with a request on its way; that request is answered whole, the client hears two GOAWAYs, the last naming the first request not acted on, the connection closes with H3_NO_ERROR, and the server holds nothing once the closing period is over. The same port is listened on again and served; and again while a connection still holds the UDP socket - the socket kept for it serves the new listener rather than the port being refused, and the old connection's request is answered. A shutdown whose request is never answered ends at its 300 ms deadline, `on_drained` once with `PROVEN_ERR_TIMEOUT` and the exchange told it was cut. A server destroyed with an exchange open tells it `PROVEN_ERR_RESET`, and the client that the connection is closed.
- Retry and stateless resets: with `http3_retry` the server's first answer is a Retry (a long header of type 3), the connection is made after it and a request answered on it; a short header to a connection ID the server never issued is answered with a stateless reset of at least 21 bytes and smaller than what came.
- Several loops on one port (v0.100.0, RFC-0037; Linux - elsewhere `proven_http_event_port_open` is `PROVEN_ERR_UNSUPPORTED` and that is what is checked): a port for two loops on two threads; no loops, an index past the port's, a server without `http3` on a port with it, and an index already taken are refused. Twelve HTTP/3 connections, each through a Retry (`http3_retry`), each at the loop that the Retry's connection ID names, each request answered (not that both loops had one: the IDs are drawn, and twelve fall to one loop once in 2,048 runs); each client then moves to a new source port (NAT rebinding) and is answered by the same loop - the system's hash of the addresses would send some to the other, the port's program follows the connection ID. A session from one connection brings its NEW_TOKEN token to new connections, made until one is aimed at the other loop (the client draws its first destination ID, whose first byte modulo the loops picks the loop: even odds a try, at most 64 - since v0.112.3; before it, eight fixed tries, which twice failed the gate under load with no word of why): each must be answered with no Retry, at the loop its first ID names, and one at the other loop - the key is the port's. A failure names its count of unanswered, retried, misrouted and crossed connections. The client's waits are bounds on a failure and are ten times as long under ThreadSanitizer (`PROVEN_TEST_BULK_SCALE`). Twelve HTTPS requests over TCP reach both loops. With loop 1 gone, a short header whose connection ID names loop 1 reaches loop 0 and gets no stateless reset; one that names loop 0 gets one. Breaks caught (each run once): no program (hash routing), the program reading the wrong byte, the ID byte not set, a reset for another loop's ID, the key not shared.

The suite is a skip in a build with `PROVEN_NO_HTTP3`.

Failure tip: inspect `net/src/http_event_h3.c`: `x_datagram` for what arrives, `d_request` and `d_body` for requests, `s_head` and `s_push` for what leaves, `d_service` for a round, `d_arm` and `d_check_time` for time, `d_bye` for goodbye. `Alt-Svc` is added in `ev_build_head` (`net/src/http_event.c`) and `s_head` (`net/src/http_event_h2.c`). Not covered here: other implementations - the private check runs curl and aioquic's client against this server, and h3spec.

### `tests/test_unit_http_event_h3_fallback` - the event-driven HTTP server, speaking HTTP/3, one datagram a call

Intent: run `test_unit_http_event_h3` again with datagrams sent one a call and no GRO asked for (RFC-0018 S-3): the way every platform but Linux and Windows sends, and the way those fall back when the system refuses `UDP_SEGMENT` or USO - so that way is a tested path on them too. The file sets the switch and includes the other test; its sub-checks are that test's.

Failure tip: if only this one fails, inspect the one-at-a-time branch of `proven_sys_net_send_segments`; otherwise as for `test_unit_http_event_h3`.

### `tests/test_unit_http_event_loops` - several loops behind one port

Intent: verify `proven_http_event_server_adopt`, the call by which a connection accepted on one thread is given to a server on another thread's loop - and that the pattern built on it keeps every connection on one thread.

Sub-checks:

- What adopt refuses, on one thread with the loop driven by hand: no server and no connection are `PROVEN_ERR_INVALID_ARG`; a connection that is not open is `PROVEN_ERR_INVALID_STATE`; an adopted connection leaves the caller's value closed and the server with one connection, and a request on it is answered; at `max_connections` adopt is `PROVEN_ERR_BUSY` and the connection is still the caller's; after `proven_http_event_server_stop_listening` it is `PROVEN_ERR_INVALID_STATE`; a server that listens again takes connections again.
- Three loops on three threads, each with a server that has no listener, and a fourth thread that accepts and deals connections in turn by posting to the loops: ninety requests on ninety connections are all answered, thirty by each loop; every accepted connection was adopted and none refused; every request was handled on the thread of the loop it was dealt to.
- The same over TLS, each connection's handshake done by the loop it was dealt to.
- Taking it apart: the acceptor is stopped and joined first, then the loops, then - after one last round of each loop - the servers.

Failure tip: inspect `proven_http_event_server_adopt` and `ev_take` in `net/src/http_event.c`. Run it under ThreadSanitizer: a report there means something of a connection was touched from the accepting thread. A count that is not thirty each means connections were not dealt in the order they were accepted.

### `tests/test_unit_ws_event` - WebSocket on the event-driven server

Intent: verify `ws_event.h` over the loopback interface, plain and again over TLS, with the library's blocking WebSocket client where a client that behaves is wanted and raw sockets where one that does not is.

Sub-checks:

- Accepting: a WebSocket is accepted from inside `on_request`, and `on_done` was called for the request it began as; a configuration with no `on_message`, a subprotocol that is not a token, and no stream are `PROVEN_ERR_INVALID_ARG`; a second accept on the same stream is `PROVEN_ERR_INVALID_STATE`; a plain request is `PROVEN_ERR_NOT_FOUND`, an upgrade for version 12 `PROVEN_ERR_UNSUPPORTED` and one with no key `PROVEN_ERR_INVALID_FORMAT`, each with nothing sent and the handler's own answer (400, 426, 400) delivered; an ordinary page is served by the same server; the subprotocol the server chose is named in the answer.
- Messages: text, an empty binary message and 150,000 bytes are echoed intact, in pieces; 180,000 bytes compressed, the handler pausing for 5 ms every eighth piece of the message - the compressed bytes not yet inflated are set aside and come first when it resumes (a byte lost there fails the echo); a message sent in three fragments is echoed as one, and one the server sends in two pieces arrives as one; a ping is answered with a pong.
- Sending: 6,000 messages pushed at a client that reads nothing until a send has been refused all arrive, whole and in order, with sends refused (`PROVEN_ERR_AGAIN`) and resumed through `on_writable`; a piece that is not first outside a message, a new message inside one, and a send after a close was sent are `PROVEN_ERR_INVALID_STATE`; a ping of 126 bytes is `PROVEN_ERR_OUT_OF_BOUNDS`; the user pointer and peer address are kept.
- Closing: a close from the client is answered and reported with its code (1000, 1001) and `PROVEN_OK`; one with no code is answered with one and reported as 1005; a close from the server (4001 with its reason, and 1000 after the push) is seen by the client and reported with `PROVEN_OK`; a code that may not be sent goes out as 1000 and a second close changes nothing; a close the client never answers ends after the close timeout with the code and `PROVEN_ERR_TIMEOUT`, and a client that answers it with a stream of pings instead is ended all the same; `proven_ws_stream_abort` ends with no close frame and 1006, `PROVEN_ERR_RESET`.
- Liveness: a silent client that answers pings stays connected for 700 ms of a 100 ms ping interval and still works; one that does not is sent a ping and dropped after the pong timeout with 1006, `PROVEN_ERR_TIMEOUT`.
- Bad input: an unmasked frame is answered with close 1002 (`PROVEN_ERR_INVALID_FORMAT`), a frame announcing 300,000 bytes with 1009 (`PROVEN_ERR_OUT_OF_BOUNDS`), text that is not UTF-8 with 1007 (`PROVEN_ERR_INVALID_ENCODING`); a client that vanishes is 1006, `PROVEN_ERR_RESET`.
- Accounting: every accepted connection was closed exactly once; `on_done` was called once for every `on_request`, upgraded or not; destroying the server ends an open connection with `on_closed(1006, PROVEN_ERR_RESET)` and the client sees it end.
- Memory: three hundred idle plain WebSocket connections hold less than 1 KiB of heap each (984 measured on x86-64 Linux; under 1,088 on Windows, whose loop socket is larger), and everything is given back when they close and when the server is destroyed. A hundred compressed ones that have each received a compressed message and sent one: with takeover each holds between 60 and 66 KiB (66,218 bytes measured: the compressor at window 11 and the decompressor, kept), without it under 1 KiB (1,016 measured; under 1,088 on Windows); all given back when they close.
- The client's takeover forbidden (`compress_peer_no_takeover`, v0.82.0): a hundred idle compressed connections that have received and sent a message each hold between 24 and 32 KiB (30,338 bytes measured on x86-64 Linux, against 66,218 with takeover both ways): the compressor alone; the answer carries `client_no_context_takeover` exactly when this side keeps no decompressor. A raw client told not to take over that sends RFC 7692's second `Hello` referring into the first is closed with 1007.
- The graceful end with WebSocket connections open: a client gets a close with 1001 and "going away" and answers it; a raw client that does not answer is ended at the 800 ms deadline; `on_closed` once for each and `on_drained` once with `PROVEN_ERR_TIMEOUT` - or `PROVEN_OK` when the only client answers.
- A send that loses the connection (v0.115.0): with an allocator that refuses during a 16 MiB send to a client that reads nothing, the send answers `PROVEN_ERR_RESET` and `on_closed` has not run; `ws` still answers - `PROVEN_ERR_RESET` to a send, a ping and a piece, close, pause and resume ignored, its user pointer kept. Then `on_closed` comes once with 1006 and `PROVEN_ERR_NOMEM` (or `PROVEN_ERR_RESET`): from the loop's next turn; inside `proven_ws_stream_abort`; inside the server's destroy before the loop turns; from the loop after a close that changed nothing; and, with the send made inside `on_message`, after the handler has returned.

Failure tip: inspect `net/src/ws_event.c` - `ws_on_input` for what arrives, `ws_on_timer` for liveness and the close timeout, `ws_end` and `ws_finish` for the end, `ws_on_closed`, `ws_late_fire` and `proven_ws_event_group_end_` for an end put off by a send. The connection underneath is `net/src/http_event.c` in its `EV_RAW` state, reached through `net/src/proven_internal_http_event.h`. The cases wait for the handler's own counters rather than for a fixed time: a client has its 101 before the handler's next line has run.

### `tests/test_unit_ws_event_client` - a WebSocket client on the loop

Intent: verify `proven_ws_event_connect` on one thread - the connection and the event-driven server it talks to sit on the same loop, which the test turns - plain and over TLS, and against listeners the test answers itself for the ways a connection can fail to become a WebSocket.

Sub-checks:

- What the call refuses, with nothing begun and nothing told: no loop, no options, no `on_message`, a URL that is not absolute `ws` or `wss` or that carries credentials, `wss` with no TLS configuration, a host that is a name with no address, a header the call writes itself, a header value that would end its line, an offer of 256 bytes, a subprotocol in the server's part of the options, a compression level out of range.
- For each transport: a connection is begun and nothing happens inside the call; a send, a ping and a piece before the server has accepted are `PROVEN_ERR_INVALID_STATE`; `on_open` once, with no subprotocol and no compression when none was asked for; the peer is the server. A text message goes and comes back - a server's decoder refuses a frame that is not masked, so every message that arrives there is also a check that this side masked it - and so do text and binary messages of eleven sizes from empty to 300,000 bytes, and one sent in three pieces. A close from this side: both ends report 1000, this one once with `PROVEN_OK`.
- Compression offered to a server that takes it: agreed, a hundred thousand bytes and messages of 63 and 64 bytes go and come back, and one message is sent as it is; twenty short messages of 7, 8 and 300 bytes go and come back with takeover; offered with `compress_no_takeover`: agreed, and twenty messages of 64 and 3,000 bytes go and come back; offered to a server that does not: not agreed, messages go as they are. An abort ends the connection inside the call, once, as 1006 and `PROVEN_ERR_RESET`.
- With `compress_peer_no_takeover` (v0.82.0): offered to a server that keeps its window otherwise, and to one that forbids this side's takeover too - agreed both times, and twenty short messages of 7, 8 and 300 bytes go and come back.
- Two subprotocols offered: `on_open` is given the one the server chose. A field of the caller's (`Origin`) reaches the server. A message sent from inside `on_open` is taken and answered.
- A server that closes at once with 4001: `on_open`, then `on_closed` with that code. Fifty messages pushed by the server with this side pausing at the seventh for 60 ms: all fifty in order, none while paused. A server that pings every 40 ms and gives up after 150 more: half a second of silence later the connection is open and a message still reaches the server.
- An answer of 200 instead of 101: no `on_open`, `on_closed` once with code 0 and `PROVEN_ERR_REFUSED`.
- A send that loses the connection (v0.115.0): on a loop whose allocator refuses during a 16 MiB send, the send answers `PROVEN_ERR_RESET` with `on_closed` not run, a send and a ping after it answer `PROVEN_ERR_RESET`, and `on_closed` comes once with 1006 - from the loop, or inside `proven_ws_stream_abort`.
- Connections that do not become WebSockets, each ending in one `on_closed` with code 0: nothing listening (`PROVEN_ERR_REFUSED`, from the call or from `on_closed`); a server that takes the request and says nothing (`PROVEN_ERR_TIMEOUT` when `connect_timeout_ms` is over); one that hangs up (`PROVEN_ERR_RESET`); one that answers in another protocol (`PROVEN_ERR_INVALID_FORMAT`); a redirect, which is not followed (`PROVEN_ERR_REFUSED`); a 101 whose `Sec-WebSocket-Accept` answers another key (`PROVEN_ERR_INVALID_FORMAT`). A 101 whose head arrives in two writes is waited for and opens the connection. The request each of them received is checked: its line, `Host` with the port, `Upgrade`, the version and a key. Aborted, and closed, before it was open: ended inside the call, once.

Failure tip: inspect `net/src/ws_event_client.c` - `wsc_on_io` and `wsc_readable` for the states, `wsc_answer` for the upgrade, `wsc_gone` for the one report of a failure, the `wsc_tr_` functions for what the protocol asks of the connection - and, in `net/src/ws_event.c`, `proven_ws_event_client_new_` and `ws_frame` for a client's masked frames. Run it under AddressSanitizer: every connection here ends, and nothing may be left.

Note: the peer in every case is this library's own server or the test itself; that Node's `ws` package agrees is checked by a private program.

### `tests/test_unit_http_event_client` - the event-driven HTTP client

Intent: verify `http_event_client.h` on one thread - the client and the event-driven server it talks to sit on the same loop, driven by hand - plain and again over TLS, and against answers the test scripts itself on a listener.

Sub-checks:

- What `start` refuses, with no callback made: no loop, no `on_done`, a relative URL, a scheme that is not `http` or `https`, `https` with no TLS configuration, credentials in the URL, `CONNECT`, a method that is not a token, a header the client writes itself, a request head past `max_head_bytes` (`PROVEN_ERR_OUT_OF_BOUNDS`), and a name with no address.
- Responses: a started request returns at once with nothing called; `GET` delivers the head once, the body with its last piece marked, then `on_done(PROVEN_OK)` once; the query goes with the path; `HEAD` and 204 make no body call; an answer 50 ms later; an error status is a response; 3 MB arrive in pieces with nothing delivered between pause and resume; a chunked body arrives with its framing taken off.
- Request bodies: one held in memory is sent whole; a 16 MB body written before the connection exists is taken up to the limit and refused, then resumed through `on_writable` until the server has received exactly those bytes; a body of unknown length is sent chunked; writing past the promised length is `PROVEN_ERR_OUT_OF_BOUNDS`, ending short of it ends the request with `PROVEN_ERR_INVALID_FORMAT`, and a request with no body to write refuses write and end unharmed.
- The address apart from the name: the request connects to the address and says the name in `Host`, and over TLS that name is what the certificate is checked for - a name it is not for ends with `PROVEN_ERR_NAME_MISMATCH` and the request never sent.
- Time and endings: no answer within the response timeout is `PROVEN_ERR_TIMEOUT`; abort calls `on_done(PROVEN_ERR_RESET)` inside the call; two hundred requests (forty over TLS) in flight at once each complete once with their own body; destroying the client ends a request with `PROVEN_ERR_RESET`; the server saw every exchange end.
- Servers that answer badly: a body with no length ends whole when the server closes; a body cut short of its `Content-Length`, a chunked body with no final chunk, and a head that never finishes are `PROVEN_ERR_RESET`; interim responses are passed over and nine in a row are `PROVEN_ERR_INVALID_FORMAT`; an unasked 101 is `PROVEN_ERR_UNSUPPORTED`; something that is not HTTP and two lengths that disagree are `PROVEN_ERR_INVALID_FORMAT`; a head past `max_head_bytes`, a body announced past `max_body_bytes` and a chunked body that grows past it are `PROVEN_ERR_OUT_OF_BOUNDS`.
- A refused connection is `PROVEN_ERR_REFUSED` from `start` or from `on_done` and not both; a server the client does not trust ends with `PROVEN_ERR_UNTRUSTED` and the request never sent.
- Connections kept, counted and waited for, plain and over TLS: eleven requests one after another - small, 100,000 bytes, chunked, 204, 404, HEAD - are answered on one connection with no `Connection: close`; twenty-one in a chain, each started from the `on_done` before it, go on one; twenty at once make six connections, and no request ends before one started six or more places ahead of it; destroying the client closes the idle connections. Plain only: at `max_waiting_requests` of two the third to wait is `PROVEN_ERR_BUSY`; a waiting request aborted ends inside the call and is never sent; one that waits past `connect_timeout_ms` is `PROVEN_ERR_TIMEOUT` while the one in front goes on; a client destroyed ends the waiting one too; `max_kept_connections` of two keeps two of six; a connection idle for `idle_timeout_ms` is closed and the next request makes a new one; with `no_connection_reuse` each request says `Connection: close`, nothing is kept, and fourteen at once still make six connections; requests to two servers in turn use one connection to each; with three servers and `max_kept_connections` of two, the connection idle longest is the one closed to keep a third, whichever server it leads to. Plain and over TLS again: against a server that closes idle connections after 60 ms, three requests that each cross its close of the kept connection are answered, sent again on a new connection, with one `on_done` each.
- A connection that is kept, and one that is not, with the test as the server: after `Connection: close`, after an HTTP/1.0 response, and after bytes beyond the response, the client closes; a kept connection on which the server reads the next request and closes gets that request again, whole, on a new connection, with one `on_done`; the new connection closed too is `PROVEN_ERR_RESET` with no third sending; after part of an answer it is `PROVEN_ERR_RESET` and not sent again, for a body in memory and for one written in pieces; a request whose body was written in pieces, on a kept connection that was dead, is `PROVEN_ERR_AGAIN` and not sent again; a connection closed while idle is simply replaced; a request aborted on a kept connection ends inside the call and is not sent again; a client destroyed with a request waiting makes no connection for it; with reuse off the client closes although the server did not.
- A kept connection and a TLS server's goodbye, with the test as a TLS server that sends `close_notify` and leaves the socket open: said after the next request has gone on the kept connection, and said to the idle connection before the client has looked, the request comes again whole on a new connection and is answered with one `on_done`; said to a connection nobody uses, the client closes it and the next request makes a new one; said after part of an answer, the request is `PROVEN_ERR_RESET` and not sent again.
- `retry_unsent` over HTTP/1.1, the test taking the connection and closing it before TLS is agreed: without the setting `PROVEN_ERR_RESET` and no second connection; with one try more the request comes whole on a new connection and is answered with one `on_done`; closed twice it is `PROVEN_ERR_RESET` with no third; the time to be connected is each try's; a request whose body is written in pieces, and one the server had read, are not begun again; a try that cannot be begun or made ends the request with its own reason (`PROVEN_ERR_NOMEM`; `PROVEN_ERR_REFUSED` or `PROVEN_ERR_TIMEOUT`).
- `body_timeout_ms` and `write_timeout_ms` over HTTP/1.1, the test as the server: three bytes of a ten-byte body and no more - `PROVEN_ERR_TIMEOUT` after the head and the three bytes, by the body's limit and not the response's, the connection closed; forty-eight megabytes to a server that reads nothing - `PROVEN_ERR_TIMEOUT` by the write limit.
- `retry_delay_ms` over HTTP/1.1: a connection lost before TLS is agreed - no second connection for 100 ms, then one after the 300 ms, pause and resume meanwhile changing nothing; aborted while it waits and the client destroyed while it waits, each ending once with no connection made. `max_connections`: above it `max_kept_connections` is refused; three origins and a limit of two - the third request waits, and has the place of the first connection that falls idle, which is closed for it; at the limit with one connection idle a request to another origin has it closed at once; with one request allowed to wait the next is `PROVEN_ERR_BUSY`. A request whose place is given away as it begins to wait, to one that cannot be given a connection and whose `on_done` aborts the first from inside itself: the first ends once and is not left waiting (a use of freed memory before the guard; run under ASan).
- `retry_delay_max_ms` over HTTP/1.1: a connection closed before TLS is agreed, twice - the second connection comes after the first wait of 100 ms, no third in the first 150 ms after that, and the third when 200 have passed.

- `expect_continue` (v0.106.0): against this library's server, which says `100 Continue`, a 100,000-byte body held and sent then (well before the 5 s wait), one written afterwards in pieces, and a chunked one, each received whole; an `Expect` of the caller's with the flag refused. Against servers the test plays: the head asks to go on and no body follows it within 150 ms; one that answers 413 at once is not sent the body, written by the caller at the start - not even after the expect time - and the client closes the connection; one that says nothing gets the body after `expect_timeout_ms` (1 s) and its answer is the response. Clean under ASan and TSan. Breaks: see RFC-0041.

Failure tip: inspect `net/src/http_event_client.c` - `cl_process` for the response and the end-of-stream branch after its loop, `cl_flush` and `cl_progress` for the request, `cl_arm` for the time limits, `cl_kill` for the end. A request that never ends after the server closed is that branch: it once waited for the stash to be empty, which a half-received head never is.


### `tests/test_unit_http_event_alloc_fail` - the event-driven drivers when an allocation fails

Intent: verify that the calls that hand out a body keep their word when an allocation fails: once `on_done` has run - inside the call, when the failure ends the stream there - the call says `PROVEN_ERR_RESET`, never `PROVEN_OK`.

Sub-checks, over HTTP/1.1 (TLS without ALPN), HTTP/2 and HTTP/3, this library at both ends on one loop, the calls made from the program between the loop's rounds (as a handler answering later makes them):

- The client and its TLS configuration get an allocator that fails their N-th allocation (or growing reallocation), for N = 1, 2, ... until a whole exchange runs without reaching it: a PUT of 40,000 bytes with no length, written 1,000 bytes at a time. Every request ends; no `proven_http_event_request_write` says `PROVEN_OK` after `on_done`, or `PROVEN_ERR_RESET` before it.
- The same for the server and its TLS configuration, against a client on the heap: a compressed response begun later, written 1,000 bytes at a time under an 8 KiB output limit and flushed once - `proven_http_stream_begin`, `_write` and `_flush` held to the same rule.
- A peer that goes, over HTTP/1.1 and HTTP/2 in the clear: the test's own socket asks for the response (identity or gzip) and closes before the program answers - with the server's bytes unread, so that the server's first send meets a reset; after reading them, so that the second does; or, compressed, between the first write and the flush. No round of the loop's comes between the close and the program's calls. Each stream ends; the same rule holds.
- The loop's own allocations failing - its N-th only, or every one from the N-th on - with both sides on the heap, a PUT and a GET on that loop. The loop allocates a few times an exchange (it keeps the buffers of bytes waiting to be sent), so this checks that a loop short of memory ends exchanges cleanly rather than any call's answer.

Each side's allocation count for one exchange is printed (about 40 to 130). Before v0.107.2 the HTTP/2 client's write failed it: with its 37th allocation failing, a write said `PROVEN_OK` about a request it had just freed. The HTTP/2 server's `begin`, `write` and `flush` each fail the peer section when their own change is undone alone (unread, read, and before the flush). The HTTP/1.1 drivers' change covers a watch the operating system refuses, which no test here can bring about; the HTTP/3 drivers' covers steps that cannot end a stream today. The allocation-failure sweep over the whole suite is the private `docs/checks/oom/` check.

Failure tip: inspect where `proven_http_event_request_write` (`http_event_client.c`, `_h2.c`, `_h3.c`) and `proven_http_stream_begin`, `_write`, `_flush` (`http_event.c`, `http_event_h2.c`, `http_event_h3.c`) take their answer: after the last pump, watch or send of the call, which can end the stream.

### `tests/test_unit_http_event_trailers` - trailers through the event-driven server and client

Intent: verify that a request's trailers reach the event-driven server after its body, and a response's reach the event-driven client after its own, over each protocol both speak, and that trailers are refused where they cannot go.

Sub-checks, over HTTP/1.1 (TLS without ALPN), HTTP/2 and HTTP/3, this library at both ends on one loop:

- A PUT written in two pieces with no length, ended with an `X-Sum` trailer after `Content-Length` as a trailer is refused (`PROVEN_ERR_INVALID_ARG`); the server reads `X-Sum` with `proven_http_stream_trailers` after the body - not in `on_request` (`PROVEN_ERR_INVALID_STATE`) - and still in `on_done`, and it matches the body.
- The server's `Content-Type` as a trailer refused without ending its response; its two trailers read by the client with `proven_http_event_request_trailers` after the response body - not in `on_response` - and still in `on_done`.
- First, on a client with no connection yet: a request ended with trailers at once, with no body - before it is on a stream over HTTP/2 and HTTP/3.
- A compressed response (`Content-Encoding` checked) decoded whole, its two trailers after the compressor's last bytes - over HTTP/3 the only case in which body bytes are still queued when the trailers are asked for.
- A request body with a length: `proven_http_event_request_end_trailers` is `PROVEN_ERR_INVALID_STATE`, and with no fields `PROVEN_ERR_INVALID_ARG`; a response with a length refuses trailers (`PROVEN_ERR_INVALID_STATE`) and has none.

Not covered here: a received field that may not be a trailer over HTTP/2 and HTTP/3 (this library will not send one; the HTTP/1.1 decoder's dropping is in `test_unit_http_body`, and the shared copy drops by the same function).

Failure tip: inspect `ev_end` in `net/src/http_event.c`, `s_push` and `proven_http_event_h2_end_` in `http_event_h2.c` (and the HTTP/3 one), `cl_end` in `http_event_client.c`, `r_push` and `proven_http_event_client_h2_end_` in `http_event_client_h2.c` (and the HTTP/3 one), and the `trailers_` helpers in `http_coding.c`.

### `tests/test_unit_stream_checks` - stream checks

RFC-0060's checked build, `./nob build -cflags -DPROVEN_HTTP_STREAM_CHECKS=1`. Without the switch there is nothing to check and the test passes saying so.

Sub-checks:

- After `on_done`: each of the 18 public stream functions on a finished HTTP/2 stream, and on an HTTP/1.1 one whose connection is gone, panics once and answers INVALID_STATE, NULL, 0 or nothing. An HTTP/1.1 stream whose connection is open is refused without a panic.
- A lent body: left alone, no panic; one byte changed before `on_done`, one.
- What is kept: after 300 requests 300 more hold no more memory, and the server's end gives all of it back.

Failure tip: inspect `EV_GONE` and `proven_http_stream_gone_` (`net/src/http_event.c`), and `H2_LENT_CHECK` (`net/src/http_event_h2.c`).

### `tests/test_unit_http_event_client_h2` - the event-driven HTTP client, speaking HTTP/2

Intent: verify that the event-driven client with `http2` or `http2_cleartext` on puts its requests to an origin on one HTTP/2 connection that it keeps, through the callbacks and request calls an HTTP/1.1 program uses; that every request still ends exactly once; and that an origin which speaks only HTTP/1.1 is served as that without the caller's objects changing. Client and server (the event-driven server with HTTP/2 on) share one loop, driven by hand.

Sub-checks:

- Making a client: `http2` with a TLS configuration that does not offer `h2`, a TLS configuration that offers `h2` without `http2`, and `http2` with no TLS at all are each `PROVEN_ERR_INVALID_ARG`.
- The cases, in the clear (prior knowledge) and over TLS (ALPN): a request that reports protocol 1 while its connection is being made and is answered over HTTP/2 with the user pointer it was given; forty requests at once, all answered and each ended once, on one server connection; a 400,000-byte download; a compressed download delivered decoded - in gzip in the clear, in zstd over TLS, where the server offers it -; a handler's own Zstandard (200,000 bytes in two raw blocks), asked for with `zstd, gzip` and delivered decoded; HEAD; a 200,000-byte body from memory, larger than a window, echoed; bodies written in pieces of known and of unknown length, refused and resumed by `on_writable`, which is never called from inside the caller's own write; a download paused at its head - plain and compressed - with nothing delivered while paused and all of it on resume; an aborted request ending at once with `PROVEN_ERR_RESET` and the next request on the same connection; `on_done` never inside `proven_http_event_client_start`; the connection closed after `idle_timeout_ms` and a new one made for the next request; a client destroyed with five requests open, each told once.
- The server's limit on streams: at a limit of three, twenty-three requests are all answered on one connection; the twenty-first to wait is `PROVEN_ERR_BUSY` at `max_waiting_requests` of twenty; and twelve requests started at once on a connection that does not exist yet are all answered, none having been sent ahead of the server's settings.
- A server that says goodbye: at a limit of two streams and six requests, the server stops listening - the two it had taken are answered, the four that were waiting end with `PROVEN_ERR_AGAIN`, each once; the connection goes; a request started again makes a new one.
- `http2_cleartext` and what the server turns out to be: against an HTTP/1.1 server, and against a listener that takes the connection and closes it without a word, every request ends once with `PROVEN_ERR_UNSUPPORTED` and no response; against one that reads the preface and says nothing they end with `PROVEN_ERR_TIMEOUT` after a `connect_timeout_ms` of 200 ms; a client destroyed while its connection waits for SETTINGS ends them with `PROVEN_ERR_AGAIN`; where nothing listens it is `PROVEN_ERR_REFUSED`; against an HTTP/2 server destroyed with one request sent and two waiting for its one stream, the sent one is `PROVEN_ERR_RESET` and the two are `PROVEN_ERR_AGAIN`; and over TLS, against a scripted peer that completes the handshake with `h2` agreed and closes before any SETTINGS, the requests are `PROVEN_ERR_AGAIN`.
- Two origins, one client: twelve requests, six to each of two servers, are answered on two connections, one for each origin.
- What the server is told: for three hosts - an IPv4 address, a name in mixed case, an IPv6 address in brackets - each asked twice (the first request waits for its connection, the second is put on a stream from inside the call), the handler sees the path and query as written and the authority in lower case with its port, although the caller's URL is overwritten as soon as the call returns; a URL with a query and no path is `PROVEN_ERR_INVALID_ARG` from the call on a connection that is up; bodies of 700 and 3,000 bytes, one that lies in the request's allocation and one that does not, come back whole.
- Time: a request the server does not answer ends with `PROVEN_ERR_TIMEOUT` after `response_timeout_ms`, and the next is answered on the same connection.
- `retry_unsent`, with the test as the HTTP/2 server (the engine and a socket): with one try more, three requests waiting behind a goodbye go to a new connection, the oldest first, with nothing told, and all five are answered once - a 3,000-byte body arriving whole on the new connection; a request the goodbye left out comes again with its body; a stream refused on a connection that goes on is put on that connection again, on a new stream; refused twice it is `PROVEN_ERR_AGAIN` with no third sending; after `on_response` and for a body written in pieces nothing is sent again; a request waiting on a connection that is lost goes to a new one while those that were sent are `PROVEN_ERR_RESET`; a second goodbye is the end at one try and survived at two; a request left out by a second, lower goodbye joins the connection the origin already has; a client destroyed makes no connection for a waiting request; the time to be connected is each try's, and a time limit is not tried again; `PROVEN_ERR_UNSUPPORTED` is not tried again; a try that cannot be begun ends the request with its own reason - `PROVEN_ERR_NOMEM` from an allocator that refuses, `PROVEN_ERR_REFUSED` (or `PROVEN_ERR_TIMEOUT`, where a refusal takes longer than the time to be connected) from a server that stopped listening - not with `PROVEN_ERR_AGAIN`.
- A reset where the end belongs, the test as the server: six requests, each answered with five bytes and RST_STREAM - with `content-length: 5` and `NO_ERROR` the request ends `PROVEN_OK` with the whole body, also when it was paused as the body and reset came (given the body on resume) and when its own 300,000-byte body was still going out (the rest not sent); with a length of 6, with no length, or with `CANCEL` it ends `PROVEN_ERR_RESET`; the connection goes on.
- A head too large, the test as the server: a HEADERS frame written by hand past the engine (which honours the client's `SETTINGS_MAX_HEADER_LIST_SIZE`) - `:status 200` and a literal field of 700 bytes - to a client whose `max_head_bytes` is 600: the request ends `PROVEN_ERR_OUT_OF_BOUNDS`, once, with nothing delivered.
- `body_timeout_ms` and `write_timeout_ms` over HTTP/2, the test as the server: a response head and three bytes of a body that is not ended; forty-eight megabytes to a server whose windows let them all be sent and which reads nothing. `PROVEN_ERR_TIMEOUT` both times, by the right limit.
- A connection out of stream numbers, the next number put at the end by an internal call: the last number is used; one more request is `PROVEN_ERR_AGAIN` from the call and the same call made again makes a new connection at once; the old connection is closed when its last request has ended. With a request waiting for a stream when the numbers run out: `PROVEN_ERR_AGAIN` without `retry_unsent`, a new connection and an answer with it.
- An origin that speaks only HTTP/1.1 (a TLS server that does not offer `h2`): six requests started before that was known, and a seventh whose body is still to be written, are all answered over HTTP/1.1, each with its user pointer, by the objects the caller already held; a later request goes straight to HTTP/1.1.
- Turns: two request bodies, four megabytes and with it eight, to a server whose windows hold both: the first arrives whole while the second is under way. `http2_window_bytes`: above 2^31-1 refused; of a paused response the server can send 65,535 bytes by default and 300,000 with the setting, and then no more. Windows that grow (v0.75.0): with `http2_window_bytes` 0, the client's response streams (an 8 MiB download) and the server's request streams (an upload of 200,000 bytes) may grow to 16 MiB; with 300,000 on both sides, both stay at 300,000. On loopback the round trip is too short for a window to need to grow; the growth itself is `test_unit_h2_conn`'s.
- `retry_delay_ms` over HTTP/2: three requests behind a goodbye go to a new connection when the 300 ms have passed, in order; a refused stream comes back on the same connection after the wait, its place taken meanwhile by one that waited; two refused 150 ms apart each have their own wait; aborted while it waits; the client destroyed while it waits is `PROVEN_ERR_AGAIN`. `max_connections` 1 over HTTP/2: the next entry. Across the protocols, a client that may have one connection: an HTTP/1.1 request to another origin waits while an HTTP/2 connection is in use, and has its place as soon as that has nothing on it.
- Waiting for the client-wide limit (v0.43.0): with one connection allowed and in use, a request to a second origin is taken and waits on no connection; a second waits behind it and a third is `PROVEN_ERR_BUSY` (`max_waiting_requests` 2); one aborted while it waits ends once; when the first connection has nothing on it, it is closed and the request that waited is put to its origin; with no place in `connect_timeout_ms` a waiting request ends with `PROVEN_ERR_TIMEOUT` and the request in flight is undisturbed; a body written in pieces for a request that waits - a write takes nothing, an end with nothing written makes it bodiless, an end short of a promised length is `PROVEN_ERR_INVALID_FORMAT`; the client destroyed while two wait ends each once with `PROVEN_ERR_RESET`. A request whose wait before another try ends with no place free waits for one and is then put to its origin on a new connection; so does a request a goodbye left out while its connection finishes another. And across protocols: an HTTP/2 request waits for the place an HTTP/1.1 connection has, and gets it when that exchange is over.
- `retry_delay_max_ms`: 150, 300 and then the bound of 500 however many tries there were; a bound below the first wait is `PROVEN_ERR_INVALID_ARG`; a request refused twice waits its doubled wait, and one refused for the first time meanwhile is put again alone when its own shorter wait is over - the list is kept in the order they are due; with no bound the wait is the same before every try.
- A visit: an upload of 128 MiB to a server on another thread with a 256 MiB window; no round of the loop takes more than 3 MiB of it (the bound is 1), and all of it arrives. Planted breaks: no bound, and no call back after it.

Failure tip: inspect `net/src/http_event_client_h2.c` - `proven_http_event_client_h2_start_` for the connection a request joins, `r_submit` and `c_submit_waiting` for what is sent and when, `c_response` and `c_body` for what arrives, `c_fall_back` for an HTTP/1.1 origin, `c_pump` for the round. A forwarded request's `face` is in `net/src/http_event_client.c`.

### `tests/test_unit_http_event_client_h3` - the event-driven HTTP client, speaking HTTP/3

Intent: verify that the event-driven client with `http3` sends over HTTP/3 (RFC 9114, over QUIC) exactly the requests that ask for it, through the same callbacks and request calls as the other two protocols, and that a server it cannot reach that way is an error the caller sees, never a fall back to TCP. The server is this library's event-driven server with `http3` on, on the same loop, over real UDP on loopback - this library at both ends - in one thread.

Sub-checks:

- Making a client: `http3` without TLS, over a TLS configuration that does not offer `h3`, a configuration that offers `h3` to a client without `http3`, `http3_window_bytes` above 2^31-1, and `http3_fallback` without `http3` are each `PROVEN_ERR_INVALID_ARG`. A request asked over HTTP/3 on an `http` URL, and one on a client without `http3`, is refused.
- Requests and responses: a request asked over HTTP/3 says protocol 3 from the start and is answered, the server seeing one QUIC connection; the same client's request that does not ask goes over HTTP/2; forty at once on the one connection, each whole and ended once; 3 MB down; a compressed download decoded (zstd, as asked); HEAD; a 404; a body in memory of 600,000 bytes - more than a stream's send buffer - and bodies written in pieces of known and unknown length, echoed whole, `on_writable` called and never from inside the caller's own write; a paused download held back by flow control and delivered whole after the resume, and a paused compressed one delivered decoded, nothing delivered while paused; the target and the authority, with its port, that the server sees; an abort, and the next request on the same connection; `on_done` never inside `start`; the connections idle past the idle timeout closed, and a new one made for the next request; a client destroyed with five requests open telling each once, and every server handler seeing its end.
- No fallback: a request asked over HTTP/3 to a port where only a TCP listener waits ends with `PROVEN_ERR_TIMEOUT` after its 400 ms `connect_timeout_ms`, with no response and no TCP connection tried; a client that trusts no certificate ends its request with `PROVEN_ERR_UNTRUSTED`, the request never sent.
- Fallback to TCP (`http3_fallback`, RFC-0031; `http3_fallback_ms` 300): a request asked over HTTP/3 to a server that listens over TCP only (nothing on its UDP port) says protocol 3, then is answered over TCP in HTTP/2 on the same object (protocol 2, the server seeing no HTTP/3), within 5 s though `connect_timeout_ms` is 20 s, and the client counts no request left; the next request to that origin goes over TCP from the start (protocol not 3 at once); once the origin is forgotten (a test hook, as five minutes would) a POST of 1,000 bytes whose writes are refused before the switch gets `on_writable` after it and is echoed whole over HTTP/2; a server that refuses `h3`, with nothing on its TCP port, sends the request to TCP at the refusal - `PROVEN_ERR_REFUSED` in under 4 s though `http3_fallback_ms` is 5 s; a client that trusts no certificate still ends with `PROVEN_ERR_UNTRUSTED`. Planted faults (no fallback, no memory of the origin, no `on_writable` after the switch) each fail it.
- A server that says goodbye: with two requests on the server's only two streams (`max_concurrent_streams` 2) and three more waiting for a stream, the server stops listening and listens again on the same port; its GOAWAY sends the three waiting, with `retry_unsent` 1, to a new connection, where they are answered over HTTP/3 - the server seeing five requests on two connections - and, with `retry_unsent` 0, ends them with `PROVEN_ERR_AGAIN`, never sent. The two the server holds wait on, and end with the client.
- Time: a request nobody answers ends with `PROVEN_ERR_TIMEOUT` after `response_timeout_ms`, and the next request is answered on the same connection.
- A server that breaks the rules: a scripted server in the test - QUIC from the engine, HTTP/3 frames written by hand, one connection - answers by path. A 103 before a 200 is passed over (one response, its body whole); a stream that ends after a 100, a field name in capitals and a head without `:status` each end the request with `PROVEN_ERR_RESET` and no response; a head with a field of 700 bytes to a client whose `max_head_bytes` is 600 ends it with `PROVEN_ERR_OUT_OF_BOUNDS` and nothing delivered; a body of 50 bytes under a Content-Length of 100 ends it `PROVEN_ERR_RESET` with the body never ended, and 50 under 10 on a stream left open with no more than 10 bytes delivered; a reset 50 ms after the head and 10 bytes delivers both, then `PROVEN_ERR_RESET`; `H3_REQUEST_REJECTED` sends the request again (`retry_unsent` 1) and it is answered; trailers end the body and are not passed on; a `br` body is decoded to the 3,000 bytes libbrotli was given (not in a build with `PROVEN_NO_BROTLI`); all of them on one connection, which then answers `/hello`.
- `max_connections` across protocols: a client of one connection; an HTTP/2 request waits while an HTTP/3 request (answered after 60 ms) holds the only place, and is answered over its own connection after it; the same with the protocols the other way round.
- A server that refuses `h3`: the scripted server with a TLS configuration that offers only `h2` - a client that offers `h3` alone over QUIC gets `no_application_protocol`, and the request ends with `PROVEN_ERR_UNSUPPORTED`, never sent.

The suite is a skip in a build with `PROVEN_NO_HTTP3`.

Failure tip: inspect `net/src/http_event_client_h3.c`: `r_submit` and `r_push` for what leaves, `c_event` for what arrives, `c_round` for a round and for when `on_writable` is called, `c_check_time` and `c_arm` for time, `c_open` for a connection, `c_close_reason` for what a failed handshake means, `r_unsent` and `r_place` for a request sent again after a GOAWAY. The choice of protocol is the `http3` branch in `proven_http_event_client_start_h1_` (`net/src/http_event_client.c`). Not covered here: other implementations - the private check runs this client against aioquic's server and public servers; a request refused with `H3_REQUEST_REJECTED` after the second GOAWAY, which is bound to timing.

### `tests/test_unit_http_event_client_h3_fallback` - the event-driven HTTP client, speaking HTTP/3, one datagram a call

Intent: run `test_unit_http_event_client_h3` again with datagrams sent one a call and no GRO asked for (RFC-0018 S-3), as `test_unit_http_event_h3_fallback` does for the server. Its sub-checks are that test's.

Failure tip: if only this one fails, inspect the one-at-a-time branch of `proven_sys_net_send_segments`; otherwise as for `test_unit_http_event_client_h3`.

### `tests/test_unit_http_event_client_resume` - the event-driven HTTP client, resuming TLS sessions

Intent: verify RFC-0020's session reuse in the event-driven client, against the event-driven server on the same loop over loopback: a second connection to an origin offers the TLS session the last one learned, and the server takes it. Whether a request's connection resumed is read through an internal hook (`proven_http_event_request_resumed_`).

Sub-checks:

- HTTP/1.1 with `no_connection_reuse` (a connection a request): the first connection makes a full handshake, the next two resume; with the TLS configuration's `no_resumption`, none does.
- HTTP/2: when the first connection has gone idle and closed (100 ms), the second connection resumes.
- HTTP/3 (not in a build with `PROVEN_NO_HTTP3`): after a request over HTTP/2 the first QUIC connection does not offer the session learned over TCP; the second QUIC connection resumes.
- A server that changed: the origin's server is replaced, on the same port, by one with other ticket keys; the next connection's ticket is refused and it is answered all the same, and the one after resumes the new server's session. Replaced again by a server that resumes nothing and issues no ticket: the ticket is refused and nothing takes its place, and the cache no longer holds it - a dead ticket is not offered for ever.
- Connections at once: after one request has learned a ticket, three started together, each a connection of its own, all resume it, and the next connection still resumes - a connection stores what it learned, never what it merely carried.
- The cache's bound, through the internal calls: 65 origins over TCP, the oldest used again before the 65th - the least recently used (the second) is given up, the one used again kept, the newest there; a host name is matched without regard to case; QUIC's session for an origin is kept apart and untouched, an origin known only over TCP gives QUIC nothing, and another port is another origin.

Failure tip: inspect `proven_http_event_client_session_start_` and `_keep_` in `net/src/http_event_client.c`, and where each path calls them: `cl_conn_open`, `cl_conn_keep` and `cl_conn_close`; `c_open` and `c_close_socket` in `http_event_client_h2.c`; `c_open`, `r_finish` and `c_kill` in `http_event_client_h3.c`. Not covered here: another server implementation's tickets.

### `tests/test_unit_http_event_early` - 0-RTT over HTTP/3, client and server

Intent: verify RFC-0021's 0-RTT between the event-driven client and server over loopback, both TLS configurations with `early_data`. Whether a request went as early data, and was accepted, is read through an internal hook (`proven_http_event_client_h3_early_`); what the handler saw through `proven_http_stream_early`.

Sub-checks:

- A GET as early data: the first connection makes a full handshake and nothing goes early; after it has gone idle and closed, the second connection's GET goes as early data, is accepted, and its handler sees `proven_http_stream_early` (and answers "early"). That connection had a new ticket after its request ended - the test waits for that ticket itself (an internal hook, `proven_http_event_client_h3_test_ticket_new_`), not for a time, and the first connection may still be open, holding its own; while it is still open (no new request may use it, through an internal hook), the next connection is made, gets the new ticket and not the one already spent on early data, and its GET is accepted early again. A GET on that connection once it is up is not early.
- A POST with a body, and a DELETE without one, each as the first request of a resuming connection: they wait for the handshake and are answered; they are never sent early, and the handlers never see them as early.
- 425 from a handler: a handler that will not act on an early copy answers 425; the client does not deliver it, sends the request again after the handshake (reported as such), and delivers the second answer (two handler calls, the first early).
- 425 from the server: a POST sent early (an internal switch lets this client do what another might) is answered 425 by the server without calling its handler; sent again after the handshake, it reaches the handler and is answered.
- Without `early_data`: a client without it sends nothing early; a server without it issues tickets that allow none.

The suite is a skip in a build with `PROVEN_NO_HTTP3`.

Failure tip: inspect `r_early_ok`, `c_submit_waiting`, the 425 in `c_response` and `r_again` in `net/src/http_event_client_h3.c`; the early branch of `d_request` in `net/src/http_event_h3.c`. The QUIC side is `test_unit_quic_conn`'s 0-RTT section, the TLS side `test_unit_tls_quic`'s early data section.

### `tests/test_unit_http_event_early_tcp` - 0-RTT over TCP, client and server

Intent: verify RFC-0027's 0-RTT over TCP between the event-driven client and server on one loop, over loopback, in HTTP/1.1 (a client that offers `http/1.1` only) and in HTTP/2 (`h2`), both TLS configurations with `early_data`. What came of a request's early data is read through an internal hook (`proven_http_event_client_early_`); what the handler saw through `proven_http_stream_early`.

Sub-checks, in each protocol:

- A GET on a second connection (the first made a full handshake and closed, leaving a ticket) goes as early data, is taken, and is answered "early" - its handler saw `proven_http_stream_early`; a GET on that connection once it is up is not early.
- A POST waits for the handshake and is answered; a POST and a GET started together: the POST waits, the GET goes early.
- 425 from a handler to an early GET: not delivered; the request goes again after the handshake (HTTP/1.1 on a new connection, HTTP/2 on the same one) and is answered, two handler calls, the first early.
- 425 from the server: a POST sent early (an internal switch lets this client do what another might) never reaches the handler; sent again, it is answered.
- Refused (the server's register of early tickets made full): the request goes again under the handshake's keys and is answered once, not early.
- A client without `early_data` sends nothing early; a server without it issues tickets that allow none.
- Six planted breaks (the server never marking early, no 425 from the server in either protocol, the HTTP/1.1 client not rewinding a refused request, the HTTP/2 client not writing its early copy again, the HTTP/2 client picking an unsafe request for early data) each fail one of these.

Failure tip: inspect `cl_flush` and `cl_settle_early` in `net/src/http_event_client.c`; `c_settle_early`, `c_submit_waiting` and `c_response` in `net/src/http_event_client_h2.c`; the early branches of `ev_process` in `net/src/http_event.c` and `d_request` in `net/src/http_event_h2.c`; the engine is `test_unit_tls`'s "early data over TCP, taken".

### `tests/test_unit_http_coding` - http: content codings

Intent: verify `Content-Encoding` in the four HTTP drivers - responses compressed when a handler asks and the client accepts, compressed bodies decoded by the clients that ask - and the helpers and the decoder under them, against bodies that zlib, libzstd and libbrotli made.

Sub-checks:

- The helpers: `proven_http_accepts_coding` against thirty-four `Accept-Encoding` values (weights of zero and above, `*`, `identity`, case, spaces, empty elements, and eight malformed ones, which accept identity only), two fields read as one list, no field; `proven_http_content_coding` against twenty values and a repeated field; `PROVEN_HTTP_CODING_ZSTD` accepted exactly as seven `Accept-Encoding` values say, and `PROVEN_HTTP_CODING_BROTLI` as seven more; `decompress_zstd` or `decompress_brotli` without `decompress` is `PROVEN_ERR_INVALID_ARG` from both clients.
- The decoder, with no sockets: each of the forty-six vectors - gzip, zlib and raw under `deflate`, two members, every optional gzip header field, a stored stream, `x-gzip`, two megabytes of zeros in two kilobytes; and cut short, cut in the header, followed by other bytes, with a wrong checksum, with a damaged block, one byte, and text mislabelled as gzip; and thirteen `zstd` bodies libzstd made - levels 3 and 19, two frames, a skippable frame first, `ZSTD`, nothing, two megabytes of zeros; cut short, cut in the header, followed by other bytes, a wrong checksum, a 16 MiB window, a dictionary; and ten `br` bodies libbrotli made - qualities 5 and 11, a 1 KiB and a 16 MiB window, `BR`, nothing, two megabytes of zeros; cut short, followed by other bytes, twice, a changed byte - whole and a byte in and a byte out at a time: what zlib, libzstd or libbrotli made decodes to what it was given, what the oracle refuses is `PROVEN_ERR_INVALID_FORMAT` (each `zstd` verdict is Node's for one frame with the 8 MiB limit, or curl's for frames in sequence; each `br` verdict is Python's libbrotli, and curl's where it agrees - curl takes a `br` stream cut short as ended). `zstd` and `br` are each decoded only for a client that asked for it. A body of no bytes is an empty body. A 206 and a coding other than gzip or deflate alone are not decoded. A whole body under 256 bytes or one that does not shrink is not compressed; text is, at four windows, and inflates to itself.
- Settings: a compression level or window outside its range, for gzip or for zstd, is `PROVEN_ERR_INVALID_ARG` from both servers; the two calls accept null.
- Choosing the coding: sixteen `Accept-Encoding` values, each for a server that offers zstd and one that does not - zstd only where it weighs at least as much as gzip, gzip as before otherwise; `proven_http_accept_weight` in thousandths; a whole body in zstd at levels 0 to 3, 6 and 9 and three windows decodes to itself.
- Servers that offer zstd: the blocking server at the zstd defaults and the event-driven one at level 6 with a 1 KiB window, through the clients that ask `zstd, gzip` - the same sizes, whole and streamed, with and without a length, the same refusals, `HEAD` - in `zstd`; a client that asks for gzip alone gets gzip, one that asks for nothing the body as it is; raw sockets with seven weightings, the body one zstd frame of the 3,000 bytes.
- Compressed responses, through the blocking client and the event-driven client against the blocking server, and through the event-driven client against the event-driven server plain and over TLS: at 0, 1, 255, 256, 3,000, 65,536 and 1,048,576 bytes, a body sent whole (gzip from 256 bytes up, with the compressed `Content-Length`), streamed with its length and streamed without (gzip and chunked) each arrive as written, with `Vary: Accept-Encoding`; bytes that do not shrink, a response that did not ask, a handler's own `Content-Encoding`, a 204, a 206 with and without `Content-Range`, and a request made after the response began are sent as they are; a `Vary` that already names the header is not repeated; a compressed response that ends short of its promise does not pass for whole; HEAD announces the encoding and the length GET sends.
- The vectors through each client, from the blocking server, whole and a byte a chunk: decoded, refused, or passed through as the table says, with the headers as the server wrote them and `Content-Length` counting what was sent.
- A gzip body with no length, from a scripted peer that ends it by closing: decoded whole by each client, and `PROVEN_ERR_INVALID_FORMAT` when the close cuts the stream short.
- Each side alone: a client that sets nothing sends no `Accept-Encoding` and gets gzip as gzip; a request's own `Accept-Encoding` replaces the client's, and with a `Range` none is sent. The decoding clients ask `zstd, br, gzip`; one with `decompress` alone asks `gzip` and is given a `zstd` and a `br` body as they were sent, in both clients.
- Bounds: the blocking client reads the same body at six read sizes from one byte up; `read_all` stops at its limit of decoded bytes with `PROVEN_ERR_OUT_OF_BOUNDS`; after a decoded body the connection carries the next request. The event-driven client delivers two megabytes from two kilobytes in pieces of at most 16 KiB; paused after every piece nothing arrives while paused and nothing is lost; `max_body_bytes` counts decoded bytes.
- A megabyte of text, compressed, to a client over TLS that pauses at every piece: the server has closed long before the client has read it all, and the request still ends whole (a regression check for the hang-up after the end, which fails on Windows without the fix).
- The event-driven server's output limit: sixteen megabytes that do not compress, to a client that stops reading for a while - writes are refused, `on_writable` resumes them, and the queue passes its limit by no more than one piece.
- A flush: a compressed response of which 3,000 bytes are written and flushed, the handler then holding the rest back until the test says go - the 3,000 reach the event-driven client decoded while the response is still open, from the blocking server and from the event-driven server plain and over TLS, and the rest follows as one gzip stream. A flush before a response or after its end is `PROVEN_ERR_INVALID_STATE`; one with nothing held back does nothing, successfully.
- Raw sockets, to both servers: an HTTP/1.0 request gets gzip with no chunks and no length, ended by the close, and it is one whole gzip stream; seven `Accept-Encoding` forms decide compression as the table says, in one piece and streamed; HEAD for a streamed response has no body.

Failure tip: inspect `net/src/http_coding.c` for the rules; `sv_zip` and the respond function in `net/src/http_server.c`; `ev_zip` and the write function in `net/src/http_event.c`; `cl_read_decoded` in `net/src/http_client.c`; `cl_decode` in `net/src/http_event_client.c`. The vectors are in `tests/test_unit_http_coding_vectors.h`, written by a private generator from zlib's output, with zlib's own verdict asserted for every row.

Note: the blocking client is not run against the event-driven server here; that pair, and curl and Python against both servers, are checked by a private program.

### `tests/test_unit_ws_deflate` - ws: permessage-deflate below the drivers

Intent: verify, with no socket, the parts of `permessage-deflate` (RFC 7692) that the drivers are built on: the frame bit, the decoder's rules for it, the negotiation, and the transform of one message.

Sub-checks:

- The frame bit: twelve headers - RSV1 on the first frame of a text or binary message parsed, reported and written back; on a continuation, a close, a ping or a pong refused; RSV2 and RSV3 refused; the writer refuses to put the bit on a control frame or a continuation.
- The decoder: without `proven_ws_decoder_allow_compressed` the RFC's compressed frame is `PROVEN_ERR_INVALID_FORMAT`; with it the message arrives marked `compressed`, its bytes untouched and unchecked, in one frame and in the RFC's two; text sent uncompressed on such a connection is still checked; the limit counts compressed bytes.
- The negotiation: twenty-five offers. Twelve can be met - the plain one, this library's own, `client_max_window_bits` with and without a value, `server_max_window_bits` bare and quoted from 9 to 15 (echoed), mixed case, a second offer taken when the first cannot be met - and are answered byte for byte; thirteen are passed over with `PROVEN_ERR_NOT_FOUND` (a window of 8, a missing or bad value, a parameter twice, an unknown one, another extension, nothing). Offers in a second header field are read; too little room is `PROVEN_ERR_OUT_OF_BOUNDS`. Fifteen answers seen by a client: accepted only in the form that was offered (with `server_no_context_takeover`, with or without a server window), refused otherwise; a client that offered nothing still refuses every extension.
- The negotiation with takeover: twelve offers to `proven_ws_deflate_accept_takeover`, answered byte for byte with takeover forbidden only where the offer asked, and with the terms (who keeps a window, the server's window) checked; a window of 8 and another extension passed over; no place for the terms is `PROVEN_ERR_INVALID_ARG`, too little room `PROVEN_ERR_OUT_OF_BOUNDS`. Fourteen answers to `PROVEN_WS_DEFLATE_OFFER_TAKEOVER` seen by `proven_ws_check_response_takeover`: every legal one accepted with its terms (each no-takeover parameter, a client window of 8 to 12, a server window of 9), and a bare `client_max_window_bits`, a parameter twice, a window of 16, two elements, an unknown parameter and another extension refused with the terms left zero.
- The negotiation without the peer's takeover (v0.82.0): eight offers to `proven_ws_deflate_accept_peer_no_takeover`, answered byte for byte with `client_no_context_takeover` always and `server_no_context_takeover` only where the offer asked, within `PROVEN_WS_DEFLATE_ANSWER_MAX`, the terms saying the client keeps nothing; `PROVEN_WS_DEFLATE_OFFER_PEER_NO_TAKEOVER` byte for byte; seven answers to `proven_ws_check_response_peer_no_takeover` - with `server_no_context_takeover` taken (with or without the client's, with a client window), without it `PROVEN_ERR_INVALID_FORMAT`; no place for the terms is `PROVEN_ERR_INVALID_ARG`, too little room `PROVEN_ERR_OUT_OF_BOUNDS` with nothing written.
- Context takeover: the RFC's shared-window example (7.2.3.2), a second `Hello` that is a match into the first, read through one kept decompressor and refused by a decompressor of one message; a first message ending in a final block (7.2.3.4) and two after it that reach back across it; `proven_inflate_restart` keeps the window where `proven_inflate_reset` forgets it; 200 chat messages of about 70 bytes through one compressor at window 11 and one decompressor, every one back byte for byte, in under a third of their size and under half of what each compressed on its own takes (2,021 bytes, 12,729 and 13,625 raw, measured).
- The examples of RFC 7692 section 7.2.3 - one block, a block with no compression, a final block, two blocks - each inflated to `Hello` at nine combinations of input step and output room, the first also as the RFC's two fragments; the one byte `00` is an empty message.
- Both ways: messages of ten sizes from one byte to 300,000, whole and in two and seven parts, at varying levels and windows, compressed through buffers of 16 and 4,096 bytes and read back byte for byte; a whole message does not end in the four closing bytes; a flushed part keeps them; an empty last part is the single byte `00`.
- Refusals: 200,000 of one letter pass a limit of exactly their size and are `PROVEN_ERR_OUT_OF_BOUNDS` one byte under it; text that inflates to invalid UTF-8, or ends inside a character, is `PROVEN_ERR_INVALID_ENCODING` (and fine as binary); a character split across one-byte pieces of output is one character; a block type that does not exist and a stored block with a wrong length are `PROVEN_ERR_INVALID_FORMAT`.

Failure tip: inspect `proven_ws_frame_parse`, `proven_ws_decoder_feed`, `ws_deflate_element`, `proven_ws_deflate_accept` and `ws_check_response` in `net/src/ws.c`, and `net/src/ws_deflate.c`. The byte sequences marked RFC are copied from the published text of RFC 7692: they are another implementation's output.

### `tests/test_unit_ws_compress` - ws: compressed messages in the drivers

Intent: verify `permessage-deflate` through `ws_conn.h` and `ws_event.h` over loopback - both servers answering the same paths, the library's client and raw sockets as the other end.

Sub-checks:

- Settings: a compression level or window outside its range is `PROVEN_ERR_INVALID_ARG` from `proven_ws_conn_open` (five ways) and from `proven_ws_event_accept` (four ways, with the request still answerable); the two questions accept null. `proven_ws_conn_open` with no handshake: two ends with takeover read three repeated messages; a sender with takeover and a receiver with `compress_no_takeover` (as an end before v0.80.0) read the first and refuse the second with `PROVEN_ERR_INVALID_ENCODING`.
- Takeover on one side only, for each server: a client with takeover and a server with `compress_no_takeover`, and the reverse, agree compression and send thirty messages of 7, 200 and 9,000 bytes round, whole and in parts.
- One side's takeover forbidden (`compress_peer_no_takeover`, v0.82.0), for each server: by the client, by the server, and by both - compression agreed and thirty messages of 7, 200 and 9,000 bytes round, whole and in parts. `proven_ws_conn_open` refuses the field (`PROVEN_ERR_INVALID_ARG`, nothing made): nothing is negotiated there. A raw handshake to a server with it is answered with `client_no_context_takeover` alone.
- For each server: compression is on exactly when the client offered it and the server took it (four combinations), and a message goes round in each; text and binary at ten sizes from empty to a megabyte (to 70,000 bytes for the event-driven server, whose handler answers a message while it is still arriving), whole and in three parts, come back unchanged; a compressed message the blocking server sends in three parts arrives as one.
- The limit: a message of exactly `max_message_bytes` inflated (a few hundred bytes on the wire) is taken; one that inflates to twice that ends the connection with 1009.
- Raw sockets, for each server: a handshake by hand is answered with no parameter (takeover both ways); a server with `compress_no_takeover` answers with both no-takeover parameters, and one with takeover echoes only the one the offer asked for; the RFC's shared-window `Hello` pair and a final block followed by two matches across it are read by the server's kept decompressor, and the same bytes to a server without takeover are 1007; the same 3,000 bytes sent twice come back as 1,533 and then 35 bytes (the server kept its window); the RFC's compressed `Hello` is read and comes back uncompressed (too short to gain); ten thousand bytes sent uncompressed come back compressed, the bit on the first frame only, under two hundred bytes in all; with no offer no extension is named and the message comes back as it is; an offer of an 8-bit server window is passed over; a 10-bit one is echoed; bytes that do not inflate and text that inflates to invalid UTF-8 end the connection with 1007; the bit on a continuation or a ping, and anywhere on a connection that did not agree the extension, with 1002.
- One message as it is: on a connection that agreed to compression, a message the server was told to send uncompressed (`proven_ws_conn_set_compress`, `proven_ws_stream_set_compress`) comes back as ten thousand bytes without the bit, and the message after it is compressed again.
- Pieces and pauses, on the event-driven server: text messages of 300,000, 16,384, 100, 0 and 1,000,000 bytes (the last one letter repeated: a kilobyte on the wire, one frame) are delivered in pieces of at most 16 KiB with one first and one last piece, every byte in order, while the handler pauses after each piece - from a timer, and every third time by pausing and resuming inside the delivery itself - and nothing arrives between a pause and its resume.
- Twenty thousand compressed messages pushed by the event-driven server through a 16 KiB output limit to a client that reads nothing until the first send has been refused: all arrive in order, with sends refused and resumed through `on_writable`.
- Over TLS, a second pair of servers: compression agreed over `wss`, and text and binary messages of 0 to 70,000 bytes, whole and in three parts, back unchanged through both servers.

Failure tip: inspect `proven_ws_conn_send_part`, `wc_message_inflate` and the two handshakes in `net/src/ws_conn.c`; `ws_rx_run`, `ws_rx_hold`, `proven_ws_stream_send_piece` and `proven_ws_stream_resume` in `net/src/ws_event.c`. A wrong count from `/count` is the pause path: what was set aside in `ws_rx_hold` and how far `held_at` has moved.

Note: that Node's `ws` package and built-in client agree with both drivers is checked by a private program.

### `tests/test_unit_hpack` - hpack: header compression for HTTP/2

Intent: verify `hpack.h` (RFC 7541) - the tables, the string code, the decoder and the encoder - against the RFC's own examples and against input that is malformed, too large or damaged. Among them, that a `:path` is remembered when it is the first or comes twice in a row, and only then.

Sub-checks:

- The tables this build is linked with: 61 static entries, the first, sixteenth and last as the RFC lists them; 257 Huffman codes of 5 to 30 bits whose Kraft sum is exactly one and none of which begins another; EOS is thirty ones.
- Huffman coding: `www.example.com` codes to the RFC's twelve bytes and back; each of the 256 byte values alone, and random strings of 86 lengths, go round, with one byte too little room `PROVEN_ERR_OUT_OF_BOUNDS` both ways; five forbidden endings (EOS inside a string, padding of a whole byte, padding that is not ones or has a zero in it, a code cut off) are `PROVEN_ERR_INVALID_FORMAT`; up to seven ones of padding are accepted.
- RFC 7541 Appendix C: the four single examples of C.2 and the four sequences of C.3 to C.6 (three blocks each through one decoder; C.5 and C.6 with a table of 256 bytes, so that entries are evicted) decode to the RFC's fields in order and leave the dynamic table with the RFC's entries, newest first, and size; the integers 10 and 1337 of C.1 appear as the size updates an encoder writes.
- The encoder: C.4.1 to C.4.3 and C.6.1 are reproduced byte for byte; C.6.2 and C.6.3, where the RFC's encoder Huffman-codes a string that does not shrink and indexes `set-cookie`, are compared by decoding.
- Secrets: of five fields - `authorization`, `cookie`, one flagged sensitive, one plain, `proxy-authorization` - only the plain one enters the table, and `authorization` is sent in the never-indexed form.
- Marks read back: `proven_hpack_decode_marked` says of the same five that `authorization`, the flagged one and `proxy-authorization` came never-indexed and that `cookie` (only not remembered) and the indexed field did not, and writes no flag past the fields it gives out.
- Thirteen malformed blocks (index 0, an index past the tables, a huge index, an integer of six continuation bytes, an integer cut off, a name index that names nothing, a string past the block, a literal with no value, a block that ends inside a field, a size update after a field, one above the limit, wrong Huffman padding, EOS in a name): each `PROVEN_ERR_INVALID_FORMAT`, and the decoder then refuses a valid block too. An empty block is an empty list; two size updates may open a block.
- Limits: a list of exactly `max_list_bytes` passes and one byte under it is `PROVEN_ERR_OUT_OF_BOUNDS` with the table still updated; too many fields and too small a scratch likewise, after which the decoder still decodes; one field larger than the whole scratch is `PROVEN_ERR_INVALID_FORMAT`; five kilobytes naming a 3,000-byte entry two thousand times stop at a 16 KiB list limit and the connection could go on.
- The table: three hundred insertions into 100 bytes never hold more than two entries; an entry named by the one it evicts keeps its name; an entry larger than the table empties it; a lowered limit must be followed by a size update, an update above it is refused; an encoder whose peer lowered and raised its limit announces both sizes; an encoder with no table sends every field whole.
- Round trips: 400 generated header lists at each of four encoder table sizes, with the peer's setting changing on the way, decode to the same fields with the decoder's table never above the encoder's size; less room than the bound is refused with nothing written.
- Every proper prefix of the sixteen RFC blocks (from an exact-size allocation) is a shorter list or `PROVEN_ERR_INVALID_FORMAT`; every single-bit change is other fields or an error.
- What the encoder does not remember, and how a string is written: six hundred fields of the six seldom-repeated names (`content-length`, `content-range`, `etag`, `age`, `if-none-match`, `if-modified-since`) are each sent without indexing by the name's static index, the same field again is as long, and a field that was in the table is still one byte to send; a secret whose name is in the dynamic table is sent by that index. Strings of 0 to 300 bytes of four kinds (shorter coded, longer coded, exactly as long, and 127 bytes for 128): Huffman-coded exactly when that is shorter, the length in the form its size needs, read back whole.

Failure tip: inspect `net/src/hpack.c` - `proven_hpack_decode` for the representations and each refusal, `hp_table_add` and `hp_table_reserve` for the table, `proven_hpack_encode` for the encoder's choices, `proven_hpack_huffman_decode` for the padding rules. `net/src/hpack_tables.h` and `tests/test_unit_hpack_vectors.h` are generated from the RFC's text by a private program: a wrong table is regenerated, never edited.

Note: that other implementations agree - fourteen encoders' output read by this decoder, this encoder's output read by nghttp2 - and a run of millions of damaged blocks are a private program's.

### `tests/test_unit_h2` - h2: HTTP/2 frames and header lists

Intent: verify the stateless half of `h2.h` (RFC 9113): frame headers, the rule each frame type has, padding, settings, the small frames, and the checks that make a header list a request, a response or trailers.

Sub-checks:

- Frame headers: the preface is the RFC's 24 bytes; a SETTINGS acknowledgement and a HEADERS frame with every field at an extreme parse to their parts with the reserved bit dropped and are written back; fewer than nine bytes is `PROVEN_ERR_NEED_MORE`; a length of 2^24 or a stream of 2^31 is not written.
- Each frame type's rule, thirty-five frames: DATA, HEADERS, CONTINUATION, PRIORITY, RST_STREAM and PUSH_PROMISE need a stream; SETTINGS, PING and GOAWAY must not have one; the fixed sizes (4, 5, 8, a multiple of 6, at least 8) on both sides of their edge; exactly the largest size and one byte over; an unknown type passes unless it is too large. Each refusal carries the code RFC 9113 section 6 names and whether it ends the stream (only PRIORITY of a wrong size) or the connection. The size limit is the one given.
- Padding: the content of DATA with no flags, with padding, with nothing but padding; padding longer than what follows its length byte, and a padded frame with no room for that byte, are refused; HEADERS skips its five priority bytes; another frame type is `PROVEN_ERR_INVALID_ARG`.
- Settings: seven settings written as one frame of 42 bytes, which passes its own check and is read back, the unknown one included, then `PROVEN_ERR_EOF`; `ENABLE_PUSH` of 2 and a frame size of 16,383 or 2^24 are `PROTOCOL_ERROR`, an initial window of 2^31 `FLOW_CONTROL_ERROR`; the largest allowed values pass; five bytes are not a setting; a frame that does not fit is not begun.
- The small frames: a SETTINGS acknowledgement, PING and its acknowledgement, WINDOW_UPDATE, RST_STREAM and GOAWAY written to exact bytes and read back; an increment of 0 or 2^31 and a reset of stream 0 are not written; an increment of 0 that arrives is refused.
- Requests: GET with all four pseudo-header fields, one without an authority and in another order, OPTIONS `*`, CONNECT, and an empty path for a scheme that is not HTTP are taken apart; thirty-one malformed lists are refused, one for each rule of RFC 9113 sections 8.2 and 8.3 (missing, empty, repeated, unknown or misplaced pseudo-header fields; CONNECT with a path or scheme; names with capitals, spaces, colons, control or non-ASCII bytes; values with NUL, CR, LF or outer whitespace; the five connection-specific fields; `te` other than `trailers`); spaces inside a value, bytes above 0x7f in a value and an empty value are allowed.
- Responses and trailers: a response's status and fields; twelve malformed responses; trailers with a pseudo-header field or a connection-specific one refused.
- Extended CONNECT (RFC 8441): `:protocol` with CONNECT and scheme, authority and path is taken, with `protocol` read back; a plain CONNECT names none; `:protocol` with another method, empty, twice, or with any of scheme, authority or path missing is malformed; ENABLE_CONNECT_PROTOCOL of 2 is a PROTOCOL_ERROR.

Failure tip: inspect `net/src/h2.c` - `proven_h2_frame_check` for the per-type rules, `proven_h2_frame_content` for padding, `proven_h2_settings_next` for the ranges, `h2_field_ok` and `h2_ordinary_ok` for the header rules. A malformed list accepted here is a request that can be smuggled through a translation to HTTP/1.1.

### `tests/test_unit_h2_conn` - h2_conn: an HTTP/2 connection without a socket

Intent: verify `proven_h2_conn_t` (RFC 9113 sections 3, 5, 6 and 8): one connection in either role, with streams, flow control in both directions, the answer the protocol requires to each frame, and a bound on everything a peer can make it hold or do. No socket is involved: bytes are handed over in memory.

Sub-checks:

- The opening: a client queues the 24-byte preface and its SETTINGS frame, with push forbidden; a server queues its SETTINGS, and a WINDOW_UPDATE for the connection when its window is above the default; a server given HTTP/1.1 returns `PROVEN_ERR_INVALID_FORMAT` at the first byte having taken none and queued nothing, and a preface wrong in its last byte is refused there; five configurations out of range are refused.
- Requests and bodies: two connections exchange bodies of 0, 1, 100, 16,383, 16,384, 16,385, 65,535, 65,536 and 200,000 bytes each way through windows of 1,000, 65,535 and 1,048,576 bytes, delivered one byte at a time, seven at a time and in bulk, every byte compared; a send that was cut short is told when it may go on; fifty streams interleave, each ending in trailers, with different frame sizes, windows and header table sizes at the two ends; the peer's stream limit holds on the client's side.
- What a stream may carry: an interim response before the final one and never after; no body before the final response; the refusals of each sending call (wrong role, wrong list, a stream that is not open, a second response); the user pointer carried by events; an empty last piece; a reset from either side with its code, and data that crossed the reset dropped without comment; a response that ends before its request, seen by the client as a reset with `NO_ERROR`; what such a reset says of the response, fed whole and a byte at a time - complete (`end_stream`) after END_STREAM, after every byte its `content-length` declared in one DATA frame or two, and after a declared length of zero; not complete one byte short, without a length, with `CANCEL` or `INTERNAL_ERROR`, after HEAD or after a 204; a request and a response each with a field of 40,000 bytes, which leave as one HEADERS frame and two CONTINUATION frames - full frames, `END_STREAM` on the first and `END_HEADERS` on the last only - and arrive as one head with the field whole, with and without a header table, in one piece and a byte at a time; a list larger than the peer said it accepts is `PROVEN_ERR_OUT_OF_BOUNDS` with nothing queued; a ping answered with the same eight bytes.
- Flow control: a server that consumes nothing is sent exactly one window; consuming a little opens nothing (updates are batched) and consuming the rest does, with one `STREAM_WRITABLE`; twelve streams of 30,000 bytes that nobody consumes - answered or reset in turn - do not run the connection's window dry; a thousand DATA frames of one byte and 255 of padding, and 320,000 bytes for a stream this side reset, are no error; a window exactly filled and one byte past it, for a stream and for the connection; and a setting in transit both ways - a client that fills the default window before acknowledging a larger one is given room back at half of the default, and one that sent a frame's worth before hearing of a smaller window is given it back in full and then held to the smaller one.
- The verdict on each frame: 102 scripted conversations in all sections, each fed in one piece and one byte at a time. Section 5.1: frames on idle streams, even and descending stream numbers, DATA and HEADERS after `END_STREAM` (the stream's error), after the peer's own reset (the stream's), after both sides ended (the connection's), after this side's reset (dropped), and the frames that are always allowed. Sections 4 and 6: an oversized frame, an unknown type, the fixed sizes, padding longer than its frame, each setting's range, a settings change that overflows a stream's window, PUSH_PROMISE, GOAWAY and PING on a stream, window increments of zero and past 2^31-1, header blocks in pieces and everything that may not interrupt them, a block that is not HPACK. Section 8: an uppercase name, a missing `:path`, a connection field, each way a body can disagree with its `content-length`, trailers that do not end the stream or carry a pseudo-header field, a header list over the limit (the stream's error, with the next request still understood) and a block of more than twice the limit (the connection's). The client's side: responses on streams it never opened, `ENABLE_PUSH` from a server, DATA before a head, a response with no `:status`, an interim response that ends the stream, 101, and the responses that announce a length they do not carry (HEAD, 304).
- What a peer may do without progress: a hundred streams opened and reset at once are borne and the hundred and first ends the connection with `ENHANCE_YOUR_CALM`; a stream reset for the peer's fault counts the same, and so do a hundred and one requests each ended and then reset with `NO_ERROR` (an end only from a server); 150 resets matched by 150 streams that finish never end it at an allowance of 3; streams beyond the limit are refused and what follows on them dropped; resets of every open stream are all forgiven; sixteen empty frames in a row are borne and the seventeenth is not, for DATA and for CONTINUATION; sixty unread answers to PING fit a bound of 1,024 bytes and the sixty-first ends the connection, while five thousand that are read do not; with nobody reading, about 64 KiB of body is taken and a response on another stream is `PROVEN_ERR_BUSY` until the output has gone.
- Goodbye: a stream begun after the server's goodbye is not acted on, and the client is told it may send it elsewhere; the open stream finishes and both ends report the end with `NO_ERROR`; a goodbye with an error code is the end at once; a second GOAWAY naming a later stream is refused; with no stream open the end follows the goodbye at once.
- The text of a goodbye: GOAWAY frames with 0, 1, 27, 256, 257 and 300 bytes of debug text, fed a byte at a time, seven at a time and whole - the event's `data` is the text or its first 256 bytes, and the frame after it is read as a frame; a second GOAWAY's text takes the place of the first in the same memory and one with none says none; with no memory for the text the goodbye is reported without it. A record of two such frames - 30 and 300 bytes of text - cut short at every byte and with every bit changed, to each role, a byte at a time and whole: no feed leaves its input, no text is longer than what is kept, and nothing stays allocated.
- Fields no one may remember: a field marked with `proven_h2_conn_next_sensitive` leaves in the never-indexed form (read back with `proven_hpack_decode_marked`) and enters no table; the list after it is not marked, nor the list after one that was refused, nor one whose marks were taken back; a server's response and its trailers likewise.
- Hostile input: a recorded conversation of three requests with bodies, a ping and trailers is replayed 12,214 times to a fresh connection in each role - cut short at each of its first 2,000 bytes and every 97th after, or with one bit changed (every bit of the first 400 bytes, then one in every 53rd byte) - with the application answering as it goes: no feed takes more than it was given, every DATA event lies inside the input, and what is queued stays within its bound.
- Finding a stream: six thousand steps on one client connection - a stream opened, or one ended, mostly among the newest so that a few stay open while the numbers run thousands past them, and three times all of them at once so that the table is given back and made again - with every open stream asked for after every step and found with the pointer attached to it, and streams that have ended or not begun not found. A request refused for a header list over the peer's limit leaves no trace: once an earlier stream has ended and the table moved, the next request, which takes the refused one's number, is found with its pointer, its body goes, and every stream ends.
- Settings changed after the opening (v0.79.0): a server lowers its streams from 10 to 2 - one SETTINGS frame carrying only that setting; five streams opened before the client read it are taken, and after the acknowledgement a sixth is refused with `REFUSED_STREAM` while the five stay open. Above the creation value is `PROVEN_ERR_INVALID_ARG` for both calls, and after a goodbye `PROVEN_ERR_INVALID_STATE`. Three calls while a change is in flight send nothing until its acknowledgement and then one frame with the latest of each setting; a value equal to the one in force sends nothing. The window lowered from 65,535 to 16,384: 30,000 bytes sent before the acknowledgement are taken, and after it the stream is 16,384 short - one more byte is its `FLOW_CONTROL_ERROR`; a new stream may send 16,384 and not one byte more. Raised back to 1 MiB, 100,000 bytes before the acknowledgement are taken. A change made before the opening is acknowledged: the first acknowledgement is the opening's (its 1 MiB holds for 70,000 bytes), the second the change's. A client that lowers its streams to 1 has a second request refused at once with `PROVEN_ERR_BUSY`, and sends the frame. The connection still holds at most 400 bytes when it has only opened.
- Bodies lent (RFC-0053, internal `proven_h2_conn_send_data_ref_`): two servers answer the same four requests (bodies of 1, 16,384, 16,385 and 40,000 bytes, in pieces of 7,000, the last cut short by the connection window), one copying its bodies and one lending them, with a ping and a reset of the open stream between; their output is read 1, 9 and 4,096 bytes at a time, as pieces (at most four a call) and as first pieces only. Each call takes the same from both, the same is pending, and the bytes sent are equal - every lent byte is overwritten as soon as it comes back, so a lent byte read again would differ. Every lent byte comes back; 30,000 lent and mostly unsent come back when the connection is destroyed; bytes lent with no one to give them back to are refused; no allocation is left.
- Memory: a connection that has only opened holds one block of at most 400 bytes; a hundred open streams cost under 64 bytes each on top of one header list's buffers; idle again it holds under 3 KiB after a hundred small requests with both header tables in use, and under 1,280 bytes with none; destroying it returns everything; and each of a conversation's 23 allocations is made to fail once, ending the conversation cleanly or being done without, with nothing leaked.
- Windows that grow (RFC-0019 section 10, v0.75.0; turned on by an internal call, with a test clock): with a 10 ms round trip from the SETTINGS acknowledgement, a body of 40 MiB read at once in frames 10 us apart grows the stream's window to 16 MiB and the connection's to 24 MiB; frames 1 ms apart grow it and stop below the cap; 15 ms apart, nothing grows; a body nobody reads stops at the first window and nothing grows; without the call, and before the SETTINGS acknowledgement, nothing grows. The clock starts at 5 s, so that its start cannot stand in for a round trip.
- A ceiling on credit (RFC-0026, v0.82.0; the internal call under `proven_http_event_server_set_window`): under 1 MiB, a reader that keeps up takes forty megabytes, the stream's window grows to 1 MiB and stops, the connection's goes no further, and the sender is never allowed more than 1 MiB ahead on either; a ceiling of 30,000 below the 65,535 a connection begins with is said as its initial window in a second SETTINGS frame, and a megabyte passes under it with the sender's allowance only shrinking from the first window. A stream holding the whole first window when a ceiling of 30,000 is set, read 40,000 before the client acknowledges the lower initial window and the rest after: the client ends with exactly 30,000 to send (the lowering is counted once, not again at the acknowledgement - a stream stuck below zero before the fix). `struct proven_h2_conn` stays 400 bytes.
- Two responses at once through the connection's one window, a long one and a short one, the application writing when it is told it may: the short one arrives whole while the long one is under way, and the long one has by then sent about as much - the window is given to the streams that wait in turn (`sweep_at` in `h2c_due`).
- RFC 8441: a server with `enable_connect_protocol` says ENABLE_CONNECT_PROTOCOL of 1 in its first SETTINGS, one without and a client never; a server's 1 may be said again but not taken back (1 then 0 is PROTOCOL_ERROR for the connection); an extended CONNECT to a server that did not offer it is PROTOCOL_ERROR for its stream, to one that did it is taken and data follows, and without `:path` it is refused.

Failure tip: inspect `net/src/h2_conn.c` - `h2c_on_header` and `h2c_on_fixed` for the per-frame rules, `h2c_on_block` for what a header list is taken to be, `h2c_closed_frame` for frames that arrive after a stream ended, `h2c_stream_fault` and `h2c_fail` for the two kinds of error, `h2c_debt` and `h2c_ctl` for the bounds, `h2c_conn_credit` and `h2c_stream_credit` for the windows.

### `tests/test_unit_hash_legacy` - legacy digests: SHA-1 and MD5

Intent: verify the two digests of `hash_legacy.h` are the SHA-1 and the MD5 that formats name, bit for bit, against vectors that exist outside this repository.

Sub-checks:

- SHA-1: the FIPS 180-4 vectors - empty, `"abc"`, the 56-byte example, a sentence, and one million `a` streamed in 997-byte chunks.
- MD5: all seven messages of the RFC 1321 test suite.
- Both, at 55, 56, 57, 63, 64, 65, 119 and 120 bytes - each side of the padding boundary and of the block boundary - against the digests `sha1sum` and `md5sum` print.
- Both: a 200-byte input cut in two at every one of its 201 positions, and fed one byte at a time, gives the one-shot digest.
- The hex spellings are 40 and 32 lowercase characters, NUL-terminated; a `{NULL, 0}` view is the empty message.
- The WebSocket accept key of RFC 6455 section 1.3, from `proven_sha1` and `proven_base64_encode`.

Failure tip: inspect `crypto/src/hash_legacy.c`. A boundary-length failure points at `legacy_pad` (the `0x80` byte, the zero fill, the byte order of the bit length); a vector failure at one compression function.
- The same empty update after a partial block for SHA-1 and MD5 (v0.112.0).

### `tests/test_unit_job` - job system

Intent: verify the hosted worker-thread job system retains wakes across idle
parking, tolerates stale permits created by an external consumer, executes
submitted jobs exactly once, and shuts down cleanly.

Sub-checks:

- Initializes a job system with four workers and a 1024-entry queue.
- Lets every worker park before the first submission, then verifies later
  submissions wake them without losing work.
- Dispatches 1000 jobs.
- Uses atomics to count total executed jobs.
- Uses indexed atomics to detect duplicate or missing job execution.
- Closes an empty system to prove every parked worker receives a final wake.
- Holds the only worker inside one job while the calling thread drains four
  later jobs, proving stale retained permits neither duplicate work nor block
  shutdown.
- RFC-0009 X-003: with the only worker held busy, a 64-slot queue takes 64 group jobs and then `proven_job_group_submit` says `PROVEN_ERR_AGAIN` (not `false`) without counting the refused job; `proven_job_group_wait` returns only after the waiting thread has run all 64 itself, and their plain writes are visible; then, with four free workers, 2,000 group jobs finish on other threads and every plain write is visible after the wait (under `./nob tsan`, a decrement placed before the job runs is reported as a race); after close, `submit_ex` and `group_submit` say `PROVEN_ERR_INVALID_STATE` and the count is unchanged; a NULL system is `PROVEN_ERR_INVALID_ARG`.

Failure tip: inspect `src/proven/job.c` and `platform/proven_sys_thread.c`. For races, run `./nob tsan`. Check admission state, sequence counters, queue claim/commit ordering, and shutdown wakeups.

### `tests/test_unit_fs_position_and_sync` - file position, positional I/O, and durability

Intent: verify `seek` / `tell` / `truncate` / `pread` / `pwrite` / `sync`, and the contracts around them.

Sub-checks:

- `proven_fs_dir_open` and `proven_fs_list` tell a missing directory, a file and one without permission apart.
- `SEEK_SET` / `SEEK_CUR` / `SEEK_END` land where arithmetic says, and a read afterwards sees the right byte.
- `pread` and `pwrite` do **not** move the file position - the whole point of positional I/O.
- `pread` past the end is `PROVEN_ERR_EOF`, not a zero-byte success.
- `truncate` shortens and grows (zero-filling), and does not move the position either.
- `proven_fs_sync` succeeds on a writable file; `sync_dir` either works or returns `PROVEN_ERR_UNSUPPORTED` rather than silently returning OK where it does nothing.
- A FIFO seek is `PROVEN_ERR_UNSUPPORTED`, not `PROVEN_ERR_IO`: not being seekable is a property of a pipe, not a failure.
- `proven_fs_write_file_durable` round-trips, preserves the target's permissions, and leaves no temp file behind. That its rename outlives a power cut is not tested here.

Failure tip: inspect `proven_fs_seek` and friends in `fs/src/fs.c`, and the libc calls behind them in `platform/proven_sys_io.c`.

### `tests/test_unit_list` - intrusive list

Intent: verify zero-allocation intrusive list behavior and container-of usage.

Sub-checks:

- Initializes an empty sentinel list.
- Appends embedded nodes from caller-owned structs.
- Iterates in reverse and sums payload values.
- Removes nodes while iterating.
- Reads first and last entries through container-of style access.

Failure tip: inspect `include/proven/list.h`. Intrusive lists do not own node storage. A failure usually means `next`/`prev` linkage was corrupted or a detached node was reused incorrectly.

### `tests/test_unit_map` - hash map

Intent: verify open-addressing map behavior for integer and U8 string keys, including tombstones, growth, and scratch allocation.

Sub-checks:

- Creates an integer-key map and confirms capacity normalization.
- Inserts, retrieves, updates, and deletes entries.
- Confirms deletion reduces live length and leaves tombstones usable.
- Creates a U8 string-key map and inserts enough entries to force growth.
- Verifies all expected string keys remain reachable after rehash.
- Tracks scratch allocation during safe rehash paths.
- Walking every entry (RFC-0009 X-001): an empty map ends at once; over 1,000 integer keys one walk sees each key once with its value while removing the odd ones and updating the even ones through `proven_map_set`, `proven_map_len` follows, and a second walk sees exactly the updated survivors; adding keys until the map grows makes the next step `PROVEN_ERR_INVALID_STATE`; owned string keys come back intact; a NULL iterator is refused.

Failure tip: inspect `src/proven/map.c`. Check hash/equality callbacks, tombstone reuse, threshold calculation, and whether borrowed keys or value pointers are being used after rehash.

### `tests/test_unit_map_owned_key` - map owned-key storage

Intent: verify owned U8 keys are duplicated into map storage, survive source-buffer mutation, and free their copied bytes on remove and destroy.

Sub-checks:

- Creates a U8 owned-key map.
- Inserts a key from mutable source storage and confirms the lookup survives source-buffer mutation.
- Removes the entry and confirms the copied key bytes are released once.
- Inserts enough owned keys to force rehash and confirms every copied key still resolves after growth.
- Destroys the map and confirms all owned key allocations have matching frees.

Failure tip: inspect the owned-key duplication, cleanup, and rehash migration paths in `src/proven/map.c` if a key is lost, leaks, or follows a mutated source buffer.

### `tests/test_unit_map_keyed` - HashDoS-resistant string keys

Intent: verify a default string-key map hashes with a keyed function an attacker cannot predict, that a trusted map keeps the fast unkeyed FNV on purpose, and that both place and find keys correctly.

Sub-checks:

- A default (`proven_map_create`) string-key map has `trusted_keys == false`, and `proven_map_hash` differs from unkeyed `proven_hash_bytes` for essentially every key - a keyed hash agreeing with FNV on one key is coincidence, on all of them is FNV.
- A trusted map (`proven_map_create_trusted`) has `trusted_keys == true` and `proven_map_hash` equals FNV-1a, which is the fast path it opts into.
- Both kinds insert 500 distinct string keys, read them all back, remove half, and still resolve the survivors - a keyed hash that broke lookups would be safe and useless.
- A malformed `{NULL, size>0}` key is hashed as empty on both kinds rather than dereferenced (the trusted path once used a duplicate internal FNV that read through the NULL).
- On 64-bit targets: 256 integer keys built with the public inverse of the bit-mix finaliser all land in bucket 0 of 4096 on a trusted map (the attack is real, and the trusted hash is unchanged), spread on a default map (at most 4 in bucket 0), and are all found again (RFC-0009 S-001).

Failure tip: inspect the hash selection and the per-process key in `src/proven/map.c`. The written-first assertion is that the default must NOT equal FNV; a stub that still uses FNV lands it red.

### `tests/test_unit_memory_slicing` - memory slicing

Intent: verify owned memory can be exposed as immutable and mutable views and sliced without losing pointer or length identity.

Sub-checks:

- Creates raw byte storage and wraps it in the owned memory abstraction.
- Converts owned memory to a read-only view and checks pointer, size, and byte contents.
- Converts owned memory to a mutable view and checks that writes through the mutable view are visible through the original buffer and read-only view.
- Slices read-only and mutable views and checks offset, length, and shared backing storage.

Failure tip: inspect `src/proven/memory.c` and `include/proven/memory.h`. Most failures here are offset arithmetic mistakes, accidental copies instead of views, or unchecked slice preconditions used with the wrong ranges.

### `tests/test_unit_memory_views` - memory byte views

Intent: verify the fixed-width integer aliases, semantic pointer/offset types, alignment helpers, and the first memory slice/view contracts.

Sub-checks:

- Confirms `proven_u8`, `proven_i8`, `proven_u16`, `proven_i16`, `proven_u32`, `proven_i32`, `proven_u64`, and `proven_i64` have the expected byte widths.
- Confirms semantic pointer/size/offset types are usable for memory calculations.
- Exercises default alignment logic.
- Builds a memory core structure and confirms pointer and size fields remain exact.

Failure tip: start in `include/proven/types.h`, `include/proven/align.h`, and `include/proven/memory.h`. A width failure usually means a typedef or platform feature branch changed. An alignment failure usually means the helper no longer implements power-of-two alignment correctly.

### `tests/test_unit_mmap` - memory mapped files

Intent: verify hosted memory mapping rejects invalid flags and exposes file bytes through mapped memory.

Sub-checks:

- Creates a test file with known content.
- Rejects invalid mmap flag combinations: zero flags, private plus shared, zero protection, unknown protection bits, and misaligned offsets.
- Maps a file range.
- Verifies mapped bytes match expected content.
- Modifies mapped memory and syncs/unmaps it.
- Reads the file back to verify the modification reached disk when mapping mode requires it.

Failure tip: inspect `io/src/mmap.c` and `fs/platform/proven_sys_fs.c`. Pay special attention to offset alignment, map length, file handle lifetime, and unmap ownership.

### `tests/test_unit_pool` - pool allocator

Intent: verify the fixed-size pool allocator enforces item-size constraints and recycles freed blocks through a bounded LIFO bin.

Sub-checks:

- Initializes a pool for `proven_u64` sized blocks.
- Confirms an allocation request with the wrong size is rejected.
- Allocates several blocks through the pool and checks fallback allocation when the bin is empty.
- Frees blocks and checks `bin_len` growth up to capacity.
- Confirms freeing beyond bin capacity falls back to the underlying allocator.
- Reallocates and verifies LIFO pointer reuse.
- Tears down the pool without leaking bin storage.

Failure tip: inspect `src/proven/pool.c`. Wrong-size requests should not be silently accepted. Bin overflow must never lose ownership of the block being freed.

### `tests/test_unit_random` - OS randomness

Intent: verify the OS CSPRNG is actually wired up - it succeeds on a hosted platform, fills every byte the caller asked for, does not repeat, and is not trivially structured. None of these prove cryptographic strength (nothing a unit test does could), but each catches a real, shipped failure mode.

Sub-checks:

- `proven_random_bytes` succeeds on a hosted platform, and neither the whole buffer nor its tail is left zero (a stub, a wrong length, or an ignored error leaves zeros).
- Two draws differ (a fixed or unseeded generator repeats), and the bytes are neither all-equal (a memset) nor a simple counter.
- `len == 0` is a successful no-op, and two `proven_random_u64` draws differ.
- `proven_random_u64_checked` succeeds and draws with the platform source, refuses a NULL out, and with a failing source installed returns false with `out` 0 while `proven_random_u64` silently returns 0 (RFC-0009 S-002).
- Three job workers make 300,000 draws while the main thread keeps installing one of two sources, each of which checks it was handed its own context: no draw sees a mismatched pair, and under `./nob tsan` there is no race report (RFC-0009 S-004). Installing `NULL` restores the platform default.

Failure tip: inspect `platform/proven_sys_random.c`. A failure here is a missing or wrong OS entropy call - the `getrandom` guard keys on `GRND_NONBLOCK` from `<sys/random.h>`, not on a syscall number that was never included.

### `tests/test_unit_rng` - randomness by use case

Intent: verify the two generators against the standard each is judged by - xoshiro256** on being reproducible and non-degenerate, ChaCha20 on being *actually ChaCha20* - and the helpers on being unbiased where `% n` is not.

Sub-checks:

- xoshiro256**: the same seed replays the same 1000 words; a different seed does not. The seeds callers actually pass (0, 1, 2) are not degenerate - the bit balance over 512 output bits is near half, which a raw-counter seed fails badly. The first state word for seed 0 is SplitMix64(0), the published constant, so the expansion is checked against something the library did not invent.
- ChaCha20: the first 64 bytes of keystream match the standard byte for byte. The expected block came from OpenSSL, which was itself first verified to reproduce RFC 8439 section 2.4.2's official ciphertext - a property test cannot establish that something *is* ChaCha20, and this is the generator that guards secrets. The keystream is also chunking-independent: drawn in pieces of 1, 7, 64, 3, 61 it equals the same bytes drawn at once, which is where a block-boundary bug hides.
- Large fills (v0.114.4): whole blocks straight into the buffer, on vector lanes where there are any (AVX2, SSE2, AArch64 NEON); 13 sizes at four counter offsets near the wrap of word 12 give what one-byte draws give.
- Key erasure (v0.116.0): 40 KiB from an independent model of RFC 8439 with the erasure rule (the 16th block of each epoch is the next key, never output) equals one fill, pieces of fourteen sizes from 1 to 4,096 bytes, and words from `next`; the first 15 blocks are the plain keystream; `PROVEN_CHACHA_RNG_NO_ERASURE` gives the plain keystream throughout; the two options for a seed from entropy are ignored for a seed of one's own; 21 bytes handed out are zero in `block`; the key is replaced as soon as an epoch's last data block is made; with erasure, 16 blocks from 0xFFFFFFF0 carry into word 13.
- Reseeding every MiB (v0.116.0): two copies of a generator seeded from entropy with `PROVEN_CHACHA_RNG_RESEED_EVERY_MIB` agree for 15,360 blocks and part right after; without it two copies agree over 1.1 MB.
- `proven_random_fast_bytes` (v0.116.0): 0 bytes is true, no buffer false; two 5,000-byte fills differ and are not zero.
- Fork (v0.116.0, POSIX): after a word, a fork; parent and child draw 64 bytes each - different when seeded from entropy and from `proven_random_fast_bytes`, the same with `PROVEN_CHACHA_RNG_NO_FORK_RESEED` and with a seed of one's own.
- `proven_rng_below`: every draw is strictly below the bound, and 70,000 draws over 7 buckets land near a seventh each. Bound 0 is 0; bound 1 is 0.
- `proven_rng_range`: inside [lo, hi] inclusive; INT64_MIN..INT64_MAX (a span of 2^64-1) neither overflows nor hangs; an inverted range returns `lo`.
- `proven_rng_f64`: always in [0, 1), never 1.0.
- `proven_rng_shuffle`: a permutation at several sizes and element widths (including a 200-byte element, which catches a swap that assumes a word); count 0 and 1 are no-ops; all six orderings of three elements come up, which a biased shuffle cannot manage.
- The trait: a zero-initialised `proven_rng_t` is inert (0, and a fill that fills nothing) rather than a crash; a valid one fills the tail of a length that is not a multiple of 8.

Failure tip: inspect `src/proven/random.c`. A ChaCha keystream mismatch means a rotation, round count, or word order is wrong - it is not ChaCha20 and must not hold a key. A mismatch with the erasure model only past 960 bytes points at `chacha_rekey_from` or the erasure branch of `proven_chacha_rng_fill`; a fork mismatch at `chacha_fork_check` and `proven_sys_fork_watch` (platform/proven_sys_random.c).

### `tests/test_unit_spsc` - a queue two threads share without a lock

Intent: verify RFC-0079 phase 3 (D-112): one producer, one consumer, no lock, no allocation after
create.

Sub-checks:

- Create refusals (capacity or element size 0, an element over 64 KiB, a bad alignment, no out, no
  allocator, a capacity or block past a size, the allocator's refusal), each leaving `*out` NULL
  and nothing allocated; 5 rounded to 8; one block aligned to a cache line or more.
- FIFO order over five wraps, BUSY on the ninth push, EOF when empty with the output untouched,
  a pop into NULL, NULL arguments.
- `push_n` / `pop_n`: what fits is taken (6 of 7), none when full, the rest across the wrap in
  order, a batch dropped into NULL, batches of 0.
- 3-byte elements aligned to 256.
- Two threads pass two million 48-byte elements (a sequence number, a value made from it, padding)
  one at a time through capacities 4, 1 and 1024, and in batches of 37 in and 23 out through 64:
  each arrives once, in order and whole; the queue is empty at the end.
- Without lock-free atomics: create answers UNSUPPORTED and the test stops there.

Run under ThreadSanitizer before the release (clang): no report; a tail published with
`memory_order_relaxed` instead of release is reported.

### `tests/test_unit_ring` - bounded ring

Intent: verify fixed-capacity FIFO semantics, wraparound, full/empty detection, and overflow guards.

Sub-checks:

- Creates a ring and verifies initial head, tail, length, and capacity.
- Pushes and pops values in FIFO order.
- Fills the ring and verifies extra push is rejected.
- Pops across physical wraparound boundaries.
- Verifies empty pop rejection.
- Checks integer-overflow bounds for capacity calculations.

Failure tip: inspect `src/proven/ring.c`. The first suspects are head/tail modulo math, `len` updates, and full-vs-empty boundary handling.

### `tests/test_unit_scan` - scanner

Intent: verify scanner parsing for integers, floats, tokens, skip-until operations, format scanning, and fixed-width integer destinations. Check tokens in read-only storage with an embedded zero and no trailing sentinel.

Sub-checks:

- Scans unsigned and signed integers.
- Scans hexadecimal integers with `proven_scan_u64_hex` / `proven_scan_i64_hex` and `{:x}` / `{:X}` in a format: both cases, `0x` taken only before a digit, overflow at 2^64 and at the signed limits with the cursor restored, a sign or a `0x` at the end of the view flagged as needing more input, integer widths range-checked, and `{:x}` on a double refused with `PROVEN_ERR_INVALID_FORMAT`.
- Scans positive, negative, and exponent-style floating-point values.
- Scans tokens and string views.
- Skips until substrings and numbers.
- Confirms not-found behavior.
- Scans using `{}` and spec-style format patterns.
- Scans native and fixed-width integer aliases.
- A compound-literal view wrapped in parentheses passes through `proven_scan_fmt` as one argument and scans (the form the headers and manual chapter 1 document for every view-taking macro, RFC-0009 X-008).

Failure tip: inspect `fmt/src/scan.c`. The most common bugs are cursor advancement on failure, overflow detection, and accepting invalid trailing characters.

### `tests/test_unit_scan_f64_accuracy` - float scanner accuracy

Intent: verify float scanning preserves exact small values, signed zero, a round-trip style decimal token, exponent extremes, and cursor restoration on malformed input.

Sub-checks:

- Confirms exact bit patterns for `0.0`, `-0.0`, `1.0`, `-1.0`, `0.5`, `0.1`, and `123456789.0`.
- Confirms the parsed bits for `0.30000000000000004` match the source literal.
- Confirms `1.7976931348623157e308`, `2.2250738585072014e-308`, and `4.9e-324` remain finite and stable.
- Confirms `1e309` reports `PROVEN_ERR_OVERFLOW`.
- Confirms malformed input restores the scanner cursor to its original position.
- `tests/test_unit_scan_f64_bounds` covers underflow-to-signed-zero spellings, the true-min half threshold, subnormal-boundary spellings around DBL_MIN, and overflow boundary behavior at the same parser boundary.

Failure tip: inspect `fmt/src/scan_float.c`, especially the decimal mantissa accumulation, exponent scaling, and final finite-value check. If a malformed token leaves the cursor advanced, inspect the failure-atomic rollback path first.

### `tests/test_unit_counted_io` - counted I/O

Intent: check complete records and byte counts through typed conversion, cursor, list and console calls.

Sub-checks:

- Check integer limits, indexing, UTF-8 precision, custom fields, embedded zeros and exact capacity.
- Compare borrowed and copied names, bad input and aliased destinations. Check partial writes, a failed flush, an impossible count and a read carrying both data and an error.

Failure tip: inspect `fmt/src/format.c`, `fmt/src/record.c` and `io/src/console_in.c`.

### `tests/test_unit_stream` - writers and readers

Intent: verify one piece of code can move bytes without knowing where they go, and that the sinks refuse rather than truncate. Check the 512-byte stack limit and rejection of 513 bytes before any write.

Sub-checks:

- The same serializer writes into an owned string, a fixed caller buffer, and a file, and all three agree byte for byte.
- A full fixed buffer returns `PROVEN_ERR_OUT_OF_BOUNDS` and records `overflowed` - it does **not** truncate, and a refused write is not partially applied.
- A buffered writer holds bytes until flushed, auto-flushes when it wraps without losing any, and passes a chunk larger than the whole buffer straight through.
- `proven_reader_read_line` handles `\r\n`, empty lines, and **returns the final line even with no trailing newline**.
- A line longer than the reader's buffer is `PROVEN_ERR_OUT_OF_BOUNDS`, not a silently truncated line.
- End of input is `PROVEN_ERR_EOF`, never a zero-byte success.
- Lines arriving one byte per read (RFC-0009 P-104): a CRLF split across arrivals, an empty line, a raw read of three bytes between lines, a line that is completed after a compaction, and a final unterminated line - each exactly once. Then a source whose second read brings a newline and the next two lines at once: each comes back separately (a search position not reset after a line merged them).

Failure tip: inspect `io/src/stream.c`. Buffering uses caller-supplied memory: there is no hidden global state and no allocation the caller did not ask for.

### `tests/test_unit_stream_u16` - UTF-16 text through writers, readers and the formatter

Intent: verify u16 text goes out through every formatter sink and any writer in each encoding, and comes back line by line from each encoding, with a character split across reads carried.

Sub-checks:

- `PROVEN_ARG` on a `proven_u16str_view_t` renders UTF-8 into a string, a writer and stdout; width counts UTF-8 bytes; an unpaired surrogate fails the format.
- `proven_writer_write_u16` writes UTF-8, UTF-16LE and UTF-16BE byte-exact regardless of host byte order, with the BOM only on request; malformed text writes nothing; `PROVEN_TEXT_AUTO` is refused for writing.
- `proven_u16_reader_t` reads all three encodings through a source that returns one byte per read, explicitly and through `AUTO` with each BOM; no BOM reads as UTF-8; an explicit encoding delivers a BOM as U+FEFF.
- A line that exactly fills the buffer is a line; one unit longer is `OUT_OF_BOUNDS` and stays so; a surrogate pair is never split at the buffer edge; `read` never ends on a high surrogate.
- Malformed input, a lone surrogate, an odd trailing byte and a source ending mid-character each stop the reader with `INVALID_ENCODING` after the valid first line.
- A file round-trips in each encoding through `proven_sysio_u16_lines_open(AUTO)`, and the wrapper may be moved between calls.
- For 2,400 bytes of UTF-16LE with a surrogate pair every seven units - valid, with a lone low surrogate mid-text, and ending in a lone high surrogate - reading with every `cap` from 2 to 9 delivers the same units and ends with the same error as `cap` 512 (RFC-0009 P-103: the reader validates only `cap + 1` units per call; a window one unit too small is caught).

Failure tip: inspect the UTF-16 section of `io/src/stream_text.c` (`u16r_decode`, `proven_u16_reader_read_line`) and `render_u16` in `fmt/src/fmt.c`. A failure only with the one-byte source is the carry between reads.

### `tests/test_unit_sysio_console` - UTF-8 text through a UTF-16 console

Intent: verify the Windows console edge (`io/src/proven_internal_console.h`) against a fake UTF-16 console, on every host.

Sub-checks:

- A text written as two writes split at every byte offset, one byte at a time, and through a 5-byte buffered writer arrives as exactly the right code units.
- Malformed UTF-8 stops the write after the valid part; a character still open when the text ends is reported by finish (the flush); a failed console write reports the input bytes that went out, not the units.
- Console reads of 1, 2 or 3 units into destinations of 1 to 10 bytes return exactly the UTF-8 of the console text, and so does the line reader over it, with CR LF removed.
- Ctrl+Z as the first unit of a read is end of input; a lone low surrogate, and a high surrogate followed by the end, are refused after the valid text before them.
- On POSIX the standard streams are never consoles.

Failure tip: inspect `io/src/proven_internal_console.h`. A failure at one split offset is the write carry; at one destination size, the read carry; at one-unit chunks, the pending high surrogate. The real console is checked on Windows by `b039-console-check.c`.

### `tests/test_unit_sysio_streams` - the standard streams are writers and readers

Intent: verify stdin can be read a line at a time, that a buffered stdout holds its bytes until it is flushed and then emits them in order, and that an unbuffered standard-stream writer is out immediately.

The test puts pipes in place of the **real standard streams** - `dup2` over fd 0 and fd 1 on POSIX, `SetStdHandle` on Windows - so a pass means `proven_sysio_stdin()` / `proven_sysio_stdout()` themselves work - not a stand-in - including the short reads a pipe actually delivers.

Sub-checks:

- Lines from stdin: `first\n`, `second\r\n`, a line with spaces, and a final line with no trailing newline all come back without their newline and without a stray `\r`; the end of input is `PROVEN_ERR_EOF`, not an empty line forever.
- A buffered stdout writes **nothing** to the pipe before `proven_writer_flush`, and after it every buffered byte is out, in order. This assertion is the whole point: `proven_sysio_flush` used to claim to flush a buffer that did not exist, and this is the first time the claim could be tested - because there is finally something to flush.
- The formatter is aimed straight at a standard stream (`proven_fprintln` into the buffered writer), which could not be done before: `proven_fprint` takes a writer, and stdout was not one.
- An unbuffered standard-stream writer is in the pipe with no flush at all.
- A line longer than the buffer is `PROVEN_ERR_OUT_OF_BOUNDS`, never a silently truncated line.
- A null state or an empty buffer is `PROVEN_ERR_INVALID_ARG`.

Failure tip: inspect the standard-stream bridge in `io/src/sysio.c`. It composes `stream.h`'s writer/reader over a handle parked in caller-owned storage; it re-implements nothing, because a second buffered reader would be a second place for the same bug.

### `tests/test_unit_sysio_env` - sysio and environment

Intent: verify standard stream access, formatter-backed console output, environment lookup, missing-variable errors, and long environment-key handling.

Sub-checks:

- Uses proven sysio/formatter APIs without including `<stdio.h>` directly in the test.
- Prints structured output to prove standard stream wrappers are usable.
- Reads a likely existing environment variable such as `PATH`.
- Confirms a fake environment variable reports failure.
- Creates and reads an environment variable whose key is larger than the old fixed stack limit.

Failure tip: inspect `src/proven/env.c` and `platform/proven_sys_env.c`. Long-key failures usually mean a fixed-size C-string conversion path returned. Windows failures may involve UTF-8 to UTF-16 conversion and allocator ownership.

### `tests/test_unit_sysio_scanner` - sysio-backed scanner

Intent: verify scanner behavior over file-backed sysio data instead of only in-memory string views.

Sub-checks:

- Creates a temporary file and writes integer/token content.
- Opens the file for reading.
- Initializes a sysio scanner with an allocator-backed buffer.
- Scans two integers across the file stream and confirms EOF after the final token.
- Verifies `tests/test_unit_sysio_scanner_boundary` resumes across a chunk boundary, refills as needed, and only reports EOF after the final token is consumed.
- Cleans up scanner and file resources.

Failure tip: inspect `io/src/io_scan.c`, `fmt/src/scan.c`, and file read wrappers. If in-memory scan tests pass but this fails, suspect buffer refill or file-position behavior, especially at the current-buffer boundary.

### `tests/test_unit_sysio_scanner_init` - sysio scanner init allocator validation

Intent: verify buffered scanner initialization rejects partial allocators and leaves the scanner zero-safe on failure.

Sub-checks:

- Passes an allocator that only exposes `alloc_fn` and expects `PROVEN_ERR_INVALID_ARG`.
- Confirms the partial allocator is never called.
- Confirms a rejected initialization leaves the scanner fields cleared.
- In hosted builds, confirms a valid heap allocator still initializes and deinitializes the scanner normally.

Failure tip: inspect `proven_sysio_scanner_init` in `io/src/io_scan.c`. If a partial allocator is accepted, the full allocator trait check is missing; if the scanner keeps non-zero state after failure, the failure path is not zero-safe.

### `tests/test_unit_time_fmt` - time and formatting integration

Intent: verify time measurement, sleep duration, modern format syntax, datetime formatting, and escaped braces.

Sub-checks:

- Reads monotonic or high-resolution time before and after a short sleep.
- Confirms elapsed nanoseconds are at least approximately the requested sleep.
- Formats positional and automatic arguments.
- Converts the Unix epoch to a datetime and checks year/month.
- Formats a datetime value through `PROVEN_ARG`.
- Verifies `{{` and `}}` produce literal braces.

Failure tip: inspect `platform/proven_sys_time.c` for clock conversion and `fmt/src/fmt.c` for datetime formatting. Timing failures can be caused by a broken clock source or by assuming exact scheduling latency.

### `tests/test_unit_time_fmt_u16_parity` - `u16` matches `u8` across the whole `fmt.h` spec grammar

Intent: verify `proven_time_u16_fmt` produces the same text as `proven_time_u8_fmt` (widened to code units) for every field and every fill/align/width spec - right-align, centre, left-align, custom fill - on numeric AND named fields, plus literals and escaping, so no spec is silently dropped.

Failure tip: inspect `proven_time_u16_fmt` in `src/proven/time.c`. It renders through the u8 path (which delegates each field to the `fmt.h` spec engine) and widens the result, rather than hand-rolling a u16 parser that recognised only `:0>N`.

### `tests/test_unit_time_monotonic` - the monotonic clock

Intent: verify `proven_time_monotonic_now` is a clock a duration can be measured with.

Sub-checks:

- A hundred thousand consecutive readings never decrease, and the clock advances while it is read.
- A 30 ms sleep is measured as at least 25 ms and less than a minute. No tighter upper bound is asserted: the scheduler decides when a sleeper runs again.

Failure tip: inspect `proven_sys_time_monotonic_ns` in `platform/proven_sys_time.c`. A decrease means a settable clock is being read; a wrong magnitude means the unit, or the Windows frequency scaling, is wrong.

### `tests/test_unit_thread` - threads

RFC-0063's `thread.h`. Run under TSan too (gcc and clang); the wrong-use checks are left out there, as TSan reports them itself.

Sub-checks:

- Threads: 500 one after another, 64 at once, a stack and a name, a stack the system will not give, running and joined twice refused, a thread that joins itself.
- Mutex: eight threads adding one at a time, try_lock held and free, unlocking what is not held or another's and locking twice a panic, and the mutex usable after.
- Condition: 100,000 items through a queue of eight by two putting and two taking, a broadcast to four, a signal without the mutex, deadlines in the past, in 50 ms (not less) and at the end of the type, waiting without the mutex a panic.
- Once: sixteen threads, one run, finished before any returns, another once inside; what it wrote seen without the lock.

Failure tip: inspect `src/proven/thread.c` and `platform/proven_sys_lock.c`.

### `tests/test_unit_time_calendar` - calendar time

RFC-0059's part of `time.h`.

Sub-checks:

- A date to a time: `proven_time_from_datetime(proven_time_breakdown(t))` is `t` for the 213,503 days `proven_time_t` holds and every second around 1970; both ends to the millisecond; the years an `int` holds are OVERFLOW.
- Fields: twelve out of range, each month's last day and the day after in eight years; 23:59:60 is the next second and 60 anywhere else is refused.
- Sums and differences: nine values each way with both ends, the result or OVERFLOW with nothing written.
- RFC 3339, writing: twelve texts, the offsets to 23:59, both ends with every offset, the exact buffer size.
- RFC 3339, reading: section 5.8's examples, thirty texts that are not RFC 3339, times past `proven_time_t`, every prefix, every one-byte change refused or read as what it says, 200,000 random times there and back.

Failure tip: inspect `src/proven/time.c`: `time_days`, `time_join`, `proven_time_rfc3339_format` and `_parse`.

### `tests/test_unit_net_addr` - net: addresses as text

Intent: verify address literals parse to the bytes they name and print in one canonical form, with no socket opened and nothing asked of the system.

Sub-checks:

- IPv4: accepted literals give the right four bytes; twenty malformed ones - short forms (`127.1`, `2130706433`), leading zeros (`01.2.3.4`), out-of-range parts, stray characters and spaces - are `PROVEN_ERR_INVALID_FORMAT` and leave the output untouched.
- IPv6: nineteen accepted forms (full, compressed at each position, bracketed, with a numeric zone, with an IPv4 tail) print as the RFC 5952 spelling - lowercase, no leading zeros, the longest run of two or more zero groups compressed, the first run on a tie; twenty-five malformed ones are refused. The accepted and refused sets were cross-checked against Python's `ipaddress` module, which differs only in printing an IPv4-mapped address in hex.
- Constructors (`ipv4`, `ipv6`, `loopback`, `any`), equality including the zone, a destination too small (`PROVEN_ERR_OUT_OF_BOUNDS`, nothing reported written), an address of no family.
- Unix-domain paths: kept as given; empty, one byte too long, or holding a NUL are refused.
- `proven_net_resolve` answers a literal itself and refuses an empty name, a NUL in the name and a zero capacity.

Failure tip: inspect `internal_parse_ipv4`, `internal_parse_ipv6` and `internal_put_ipv6` in `net/src/net.c`.

### `tests/test_unit_net_tcp` - net: TCP on the loopback interface

Intent: verify each row of the stream-socket contract in `net.h`, in one thread on loopback. One thread suffices because a connection completes in the kernel's backlog before `accept` is called.

Sub-checks:

- `listen` on port 0 reports the port the OS chose; `listener_addr` agrees; each end's local address is the other's peer address; `TCP_NODELAY` sets and clears; close resets the value and closing twice is not an error.
- Bytes cross both ways; after `shutdown_write` the peer reads `PROVEN_ERR_EOF` (repeatably, never a zero-byte success) and can still answer; a read into no space succeeds with zero bytes and waits for nothing.
- A read with nothing to read is `PROVEN_ERR_TIMEOUT` after at least 75 ms of an 80 ms deadline; `PROVEN_NET_DONT_WAIT` does not wait; an accept with nobody connecting times out and hands back nothing; the connection carries data after two timeouts; data already waiting is read even with no time to wait.
- `write_all` of 48 MiB into a connection nobody reads is `PROVEN_ERR_TIMEOUT` with a count greater than zero and less than the total; the peer then reads exactly that many bytes, equal to the start of the data, and not one more. A single `write` sends a part and reports its size.
- Connecting to a port that was just released is `PROVEN_ERR_REFUSED` and leaves nothing open.
- A connect in two halves: `proven_net_connect_start` is `PROVEN_OK` or `PROVEN_ERR_AGAIN` with a socket to watch; `proven_net_connect_finish` after it is writable is `PROVEN_OK`, and the result is an ordinary connection; a refused connect is `PROVEN_ERR_REFUSED` from one of the two and leaves nothing open; finishing what is not open is `PROVEN_ERR_INVALID_STATE`.
- A peer that closes with unread data makes the other end read `PROVEN_ERR_RESET`, and a later write there is `PROVEN_ERR_RESET` rather than a signal that kills the process.
- A second listener on a bound address is `PROVEN_ERR_BUSY`; calls on a socket that is not open are `PROVEN_ERR_INVALID_STATE`; an address of no family is `PROVEN_ERR_INVALID_ARG`.
- The same exchange over `::1`, or SKIP where the machine has no IPv6 loopback.
- `localhost` resolves through the system resolver (the only case that reaches `getaddrinfo`; literals never do) to loopback addresses carrying the requested port, one of which can be listened on; a capacity of one yields one address; injected `EAI_NONAME` and `EAI_AGAIN` map to `PROVEN_ERR_NOT_FOUND` and `PROVEN_ERR_TIMEOUT` with zero results; a live name under `.invalid` is `PROVEN_ERR_NOT_FOUND` or `PROVEN_ERR_TIMEOUT`.
- POSIX only, with the descriptor limit lowered to 64 by `setrlimit`: sockets open until the limit and the next is `PROVEN_ERR_BUSY`, leaving nothing behind; a listener cannot open either; an accept with a connection pending and no descriptor free is `PROVEN_ERR_BUSY` at once rather than a wait, and the same connection is accepted after one descriptor is freed.

Where the environment refuses to open a listening socket at all, the test reports SKIP and passes.

Failure tip: inspect the deadline loop (`internal_wait_one`) in `net/src/net.c` and the reason mapping in `net/platform/proven_sys_net.c`. A run that dies with no failure message was killed by `SIGPIPE`.

### `tests/test_unit_net_udp` - net: UDP on the loopback interface

Intent: verify datagrams behave as messages.

Sub-checks:

- Three sends are three receives of matching sizes, each naming the sender; the empty datagram in the middle is a success of zero bytes; a reply to the reported address arrives.
- A ten-byte datagram into four bytes of room is `PROVEN_ERR_OUT_OF_BOUNDS` with the first four bytes, and the next receive is the next datagram.
- An empty socket times out after its deadline; a datagram sent to a port nobody holds does not break a later receive on the sending socket (one deferred refusal report is tolerated, as Linux gives).
- Close resets the value; calls on a closed socket are `PROVEN_ERR_INVALID_STATE`; a Unix-domain address is `PROVEN_ERR_UNSUPPORTED`.

Failure tip: inspect `proven_sys_net_recv_from` in `net/platform/proven_sys_net.c` - the truncation report and, on Windows, `SIO_UDP_CONNRESET`.

### `tests/test_unit_net_udp_opts` - net: UDP socket options

Intent: verify RFC-0079 phase 1 (UDP options added in v0.144.0 development): `proven_net_udp_open_ex`, broadcast, multicast options and shared delivery, buffer sizes, DSCP marking, and `proven_net_udp_clear_dscp`.

Sub-checks:

- Refusals: NULL pointers, closed sockets (`PROVEN_ERR_INVALID_STATE`), unknown `open_ex` flags, `set_broadcast` on IPv6 (`PROVEN_ERR_UNSUPPORTED`), wrong-family and non-multicast groups (`PROVEN_ERR_INVALID_ARG`), buffer sizes past `INT_MAX`, and `dscp > 63`.
- Broadcast toggles on and off on IPv4; `set_buffers` sets and reports granted sizes, leaves sizes unchanged for 0 while still reporting them, and allows NULL out-pointers.
- Multicast TTL/loop/default interface succeed on IPv4 and IPv6; two IPv4 sockets opened with `PROVEN_NET_UDP_REUSE_ADDR` on one port both receive a single multicast datagram sent to `239.255.79.1` (skipped if the host has no multicast route).
- POSIX: `set_dscp` accepts `0, 8, 40, 46, 56, 63` on IPv4 and IPv6 reporting `got == dscp`, `got` may be NULL, `clear_dscp` returns `PROVEN_OK`, and loopback send/recv still works.
- Windows: wrong-family destination is `PROVEN_ERR_INVALID_ARG`; loopback, broadcast, and multicast are `PROVEN_ERR_UNSUPPORTED` with `got == 0`; when a routable unicast destination is accepted by qWAVE, checks elevated (`46`) or standard-user (`40`) mark, forces the no-rights fallback across all tie-to-lower boundaries (`0, 4, 5, 24, 25, 46, 48, 49, 63`), fills all `PROVEN_NET_UDP_DSCP_MAX` (32) inline slots, verifies the 33rd returns `PROVEN_ERR_NO_SPACE`, clears one slot with `proven_net_udp_clear_dscp`, verifies reuse succeeds, and closes cleanly.

Failure tip: inspect `open_bound`, the multicast/buffer helpers, and the lazy qWAVE loader in `net/platform/proven_sys_net.c` and the wrappers in `net/src/net.c`.

### `tests/test_unit_net_interfaces` - net: local network interfaces

Intent: verify RFC-0079 phase 2: `proven_net_interfaces` and `proven_net_interfaces_free` enumerate local IPv4 and IPv6 addresses using the caller's allocator without exposing OS headers.

Sub-checks:

- Refusals: invalid allocator, NULL `out`, and NULL `count` return `PROVEN_ERR_INVALID_ARG` with out-parameters cleared; `proven_net_interfaces_free` ignores NULL `list`.
- Enumeration invariants: every entry has a NUL-terminated valid UTF-8 `name` within 64 bytes, family IPv4 or IPv6, `addr.port == 0`, matching `netmask` family with port 0 when present, IPv4-only `broadcast` with `PROVEN_NET_IF_BROADCAST` and port 0 when present, and non-zero `scope_id` for IPv6 link-local addresses.
- Loopback and multicast integration: at least one `UP|LOOPBACK` entry exists with `127.0.0.1` or `::1`; an enumerated `UP|MULTICAST` IPv4 interface index is accepted by `proven_net_udp_set_multicast_iface`.
- OOM sweep: fails every allocation call `1..N` via an injected allocator, asserting `PROVEN_ERR_NOMEM`, cleared outputs, and zero live allocations after each failure and after recovery.

Failure tip: inspect `proven_net_interfaces` in `net/src/net.c` and `proven_sys_net_interfaces` (lazy `iphlpapi.dll` loader on Windows, `getifaddrs` on POSIX) in `net/platform/proven_sys_net.c`.

### `tests/test_unit_net_udp_segments` - net: batched datagrams

Intent: verify the internal segment calls of RFC-0018 S-3 over loopback: datagrams of one size, the last possibly shorter, sent in one call where the platform can (Linux: `UDP_SEGMENT`, GSO; Windows: `UDP_SEND_MSG_SIZE`, USO, since v0.74.0) and one at a time where it cannot or is told not to, and received with the size reported when the kernel hands several in one receive (Linux: `UDP_GRO`). Whatever the kernel does, the receiving side must see the same datagrams.

Sub-checks:

- A marked datagram on a socket with a DSCP carries both in its traffic class byte (Linux, both families, alone and in a batch).
- The don't-fragment bit (RFC-0018 section 11): on Linux and Windows the call that sets it succeeds; on Linux the socket then reports `IP_PMTUDISC_PROBE`, and an IPv6 socket `IPV6_PMTUDISC_PROBE`; everywhere a datagram of 1,452 bytes still goes and arrives whole.
- Refusals before anything is sent: a datagram size of 0; 65 datagrams; 65,508 bytes. Nothing to send is a success.
- In four modes - the platform's way and the one-at-a-time way forced, each against a fresh receiver with GRO asked for and one without (with the one-at-a-time way forced, GRO is not granted): 1, 2, 44 and 45 datagrams of 1,452 bytes, 44 with a 300-byte last one, 1 with a 700-byte last one, 54 of 1,200 and 53 with a 1-byte last one, 64 of 60 and 63 with a 20-byte last one - every datagram received in order, its size and every byte as sent.
- How many receives held several datagrams is printed, never asserted: it depends on the kernel and the interface (0 off Linux).
- ECN (RFC-0035): over IPv4 and IPv6 loopback, a datagram alone and a batch of three, marked ECT(0) and ECT(1), are received with the mark sent or none; on Linux with the mark.

Failure tip: inspect `proven_sys_net_send_segments` and `proven_sys_net_recv_segments` in `net/platform/proven_sys_net.c` and their wrappers in `net/src/net.c`.

### `tests/test_unit_net_unix` - net: Unix-domain stream sockets

Intent: verify the stream calls over a filesystem path, and what is particular to paths.

Sub-checks:

- A listener on a path reports that path; a second listener on it is `PROVEN_ERR_BUSY`.
- Connect, accept, both directions, a read timeout, half-close and `PROVEN_ERR_EOF` behave as over TCP; `TCP_NODELAY` is `PROVEN_ERR_UNSUPPORTED`.
- After the listener closes the socket file remains: connecting is `PROVEN_ERR_REFUSED` and a new listener is `PROVEN_ERR_BUSY`. With the file removed, connecting is `PROVEN_ERR_NOT_FOUND`.

The file's presence is observed through the sockets, not through `proven_fs_stat`, which does not open a socket file on Windows. SKIP where the address family is absent.

Failure tip: inspect `to_native` and `from_native` in `net/platform/proven_sys_net.c`.

### `tests/test_unit_net_poll_transport` - net: readiness and the transport interface

Intent: verify `proven_net_poll` predicts the call that will not wait, and that the transport interface carries the same code over memory and over a socket.

Sub-checks:

- Over a transport made of memory: `write_all` continues across two-byte writes, reports the count on a failure part-way, and returns `PROVEN_ERR_IO` for a sink that accepts nothing; the reader adapter feeds a line reader three bytes at a time; `proven_fprint` writes through the writer adapter; shutdown and close reach the transport once, and are no-ops when it has none; an empty transport is invalid.
- A listener is not readable until a client connects, then is, and the accept does not wait; of three sockets only the one that can act is reported; arriving data and end of input both make a connection readable, and the read that follows returns the data or `PROVEN_ERR_EOF`.
- 65 items are `PROVEN_ERR_OUT_OF_BOUNDS` for `proven_net_poll` and accepted by `proven_net_poll_with`; scratch one byte short is refused; an impossible count has no scratch size; a closed socket's handle is invalid; a poll of nothing waits until its deadline.
- A connection as a transport: two formatted lines out, two lines in through the line reader, a 60 ms reader timeout, shutdown read as `PROVEN_ERR_EOF`, and close closing the connection.

Failure tip: inspect `proven_net_poll_with` and the transport functions at the end of `net/src/net.c`.

### `tests/test_unit_net_selector` - net: the selector

Intent: verify a registered set of sockets and a wait that reports the ready ones, for the system's kind (epoll on Linux, an I/O completion port on Windows) and for the portable kind built on poll - which must answer alike.

Sub-checks, each run for both kinds:

- An empty selector waits out its deadline. Three hundred socket pairs are registered; none idle is reported; eight made readable are reported exactly once each with their own tags; unread, they are reported again (level-triggered); read, they are quiet. Registering twice is `PROVEN_ERR_EXISTS`.
- More ready than fit: a hundred ready sockets and a report of seven. The portable kind reaches all hundred within sixty waits (it rotates its starting point); for either kind, reading each as it is reported yields all hundred exactly once.
- A socket asked nothing is not reported though it has data; asked again with another tag, the new tag comes back. A removed socket is silent; removing or changing what is not there is `PROVEN_ERR_NOT_FOUND`; it can be registered again. A closed peer makes its socket readable and the read says `PROVEN_ERR_EOF`; removed before it is closed, it leaves nothing behind. An idle socket asked about writing is writable and not readable. A socket whose sending side is full is not writable for 300 ms; read at its far end, it is reported writable to a wait that sleeps (on Windows, through the notice armed while it was full).
- Churn: twenty thousand random registrations, removals and readiness changes; after every ninety-seventh, every registered and ready socket is reported and nothing else is, and the count follows throughout. For the portable kind this is the test of its hash's deletion.
- Null pointers, a zero cap, an invalid allocator and handles that are not open are `PROVEN_ERR_INVALID_ARG`.
- A socket of which nothing is asked, and whose connection is reset, in both kinds of selector: reported at most once in twenty waits, each of which waits its 20 ms; asked about reading it is reported for as long as it asks; nothing asked again, once more and then not.
- A datagram socket, on a selector of its own: registered for reading, it is not reported with nothing waiting; a datagram waiting is reported, again while unread, and not once read - three times over; two waiting are reported until both are read; changed to writing it is reported writable with the new tag; removed, a datagram is not reported, and registered again the one that waited is. On Windows a datagram socket is not the completion port's: this is the selector's notice path (`WSAEventSelect`).

Failure tip: inspect the Selector section of `net/src/net.c` - `proven_net_selector_remove` is where the portable kind repairs its hash - and of `net/platform/proven_sys_net.c` for the system's kind; on Windows the IOCP kind is `sel_wait_iocp`, `sel_look` and `sel_arm` in `net.c` and `proven_sys_net_evt_*` in the platform file, run only where the suite runs on Windows. The `kqueue` path is compiled and run by nothing this project has. The test opens 600 sockets per kind.

### `tests/test_unit_url` - url: parsing, percent-coding, and a path that stays inside its root

Intent: verify a URL comes apart into the components that were written, and that a request path is decoded once and cannot climb out of its root.

Sub-checks:

- Twenty-one URLs split into scheme, userinfo, host, port, path, query and fragment, with absent told apart from empty; the splits were cross-checked against Python's `urllib.parse.urlsplit`. Twenty-eight texts that are not an absolute URL with an authority (relative references, raw spaces, non-ASCII, bad escapes, bad ports, malformed brackets) are `PROVEN_ERR_INVALID_FORMAT` and leave the output untouched.
- Default and effective ports; scheme comparison without case; request targets in origin-form, absolute-form and `*`, with authority-form, fragments and spaces refused.
- A query walked pair by pair: empty values, a missing `=`, empty pairs skipped, `=` inside a value.
- Percent decoding yields any byte (slash, NUL, 0xff), leaves `+` alone, works in place, and refuses a malformed escape; form decoding reads `+` as a space; the three encoders; all 256 byte values round-trip.
- `proven_url_path_resolve`: twenty-eight paths resolve to the expected clean path, including `%252e%252e` staying a file name; fifteen climbs above the root - with the dots written, encoded, and mixed - are `PROVEN_ERR_PERMISSION`; thirty-two hostile paths (encoded slash, backslash, NUL and other controls, overlong and broken UTF-8, an encoded surrogate, bad escapes) are `PROVEN_ERR_INVALID_FORMAT`; a too-small output is `PROVEN_ERR_OUT_OF_BOUNDS`.
- 200,000 paths generated from a small alphabet of dangerous pieces: every one that resolves is checked, on the output alone, to start at the root and to hold no dot segment, empty segment, backslash or control byte.

Failure tip: inspect `src/proven/url.c`. A path in the hostile tables that resolves is a path that reaches a file outside the root.

### `tests/test_unit_http_head` - http: the head parser

Intent: verify what the HTTP/1.1 head parser accepts and refuses, and the two properties callers build on.

Sub-checks:

- A request head field by field: method, target, version, headers in order with values trimmed, views pointing into the parsed buffer, `head_size` at the start of the body; an unknown method kept as `OTHER`; leading empty lines skipped and counted.
- Every proper prefix of fourteen valid requests and eight valid responses, each parsed from an exact-size copy, is `PROVEN_ERR_NEED_MORE`, and the whole is `PROVEN_OK` at exactly its length.
- Thirty-one malformed requests - bare LF and bare CR, whitespace before the colon, obsolete folding, a missing colon, control bytes, DEL and NUL in a value, doubled spaces, a tab separator, a missing target or version, a lowercase protocol name, junk after the version, a non-token method, non-ASCII in the target - are `PROVEN_ERR_INVALID_FORMAT`; HTTP/2.0, 0.9, 1.2 and 3.0 are `PROVEN_ERR_UNSUPPORTED`.
- Limits: one byte under the head limit with no end is `NEED_MORE`, at the limit it is `PROVEN_ERR_OUT_OF_BOUNDS`; a head of exactly the limit parses and one byte more does not; one field more than the array holds is `OUT_OF_BOUNDS`; a limit of 0 means the 16 KiB default.
- Response heads with and without a reason phrase; fourteen malformed ones refused.
- Header lookup without case, first-match, counting repetitions, tokens across repeated fields and inside lists; method and reason-phrase tables; the keep-alive rule for 1.1 and 1.0.
- 300,000 mutated heads (replace, delete, insert, truncate, biased toward CR, LF, space, colon, NUL) parsed from buffers of exactly their size: the result is always one of five known codes, and every accepted head ends in CRLF CRLF, keeps its views inside the buffer, and has no unpaired CR or LF and no NUL.

A separate differential program (RFC-0010, `rfc-0010-http-diff.py`) compared 20,000 generated heads with Python's `http.server`: every head this parser accepted, Python read identically.

Failure tip: inspect `http_fields` and the two parse functions in `net/src/http.c`.

### `tests/test_unit_http_body` - http: framing, the body decoder, writers and dates

Intent: verify that the length of a body is never a matter of opinion, that a body decodes the same however it arrives, and that a writer cannot be made to write a line it was not asked for.

Sub-checks:

- Request framing: none, a length (zero, and the largest 64-bit value), chunked in any case with surrounding whitespace. Nineteen ambiguous or malformed framings are `PROVEN_ERR_INVALID_FORMAT`: `Transfer-Encoding` with `Content-Length` in either order, two `Content-Length` fields equal or not, a list, a sign, an inner space, hex, an exponent, a decimal point, empty, letters, overflow, `Transfer-Encoding` on HTTP/1.0, an empty or comma-only or quoted coding. Nine codings other than a single plain `chunked` are `PROVEN_ERR_UNSUPPORTED`.
- Response framing: a length, chunked, until-close; no body for `HEAD`, 1xx, 204, 304 and a successful `CONNECT`; contradictory framing refused even on a bodiless status.
- A length-delimited body and a chunked one (extensions, a trailer, CRLF inside chunk data, the next request behind it) decoded whole, split in two at every position, and in pieces of one to seven bytes: identical payload, identical end position. Each piece is an exact-size copy and each payload is checked to lie inside it.
- The body limit: exact fits, one byte less is `PROVEN_ERR_OUT_OF_BOUNDS`, a `Content-Length` over it is refused at init and a chunk over the remaining allowance when its size is read.
- Twenty malformed chunk framings (no size, non-hex, `0x`, whitespace around the size, a sign, bare LF, wrong data length, seventeen digits, a control byte in an extension, bad trailers) are `PROVEN_ERR_INVALID_FORMAT` whole and byte by byte; the 256-byte chunk-line bound and the trailer bound; `PROVEN_ERR_INVALID_STATE` after any error; `PROVEN_ERR_NEED_MORE` from `body_end` for a body cut short.
- Writers: a request and a chunked response written field by field are byte for byte as expected and parse back, the chunks decoding to the data written. Ten values and six names with CR, LF, NUL, another control, or edge whitespace are `PROVEN_ERR_INVALID_ARG`, as are a target with a space or line break, a reason with a line break, a status outside 100-999 and a zero-size chunk - and through all of it the length does not move and no byte of the buffer is written. Exact-fit and one-byte-short buffers.
- Dates: the RFC 9110 example and five other moments format as expected; the three accepted forms parse to the same instant; the two-digit-year rule; twenty-six invalid texts refused (wrong weekday, 30 February, lowercase, a missing zero, ISO 8601); a leap second accepted; 200,000 random moments across the whole range of `proven_time_t` round-trip; a date past April 2262 is `PROVEN_ERR_OVERFLOW`.
- Trailers (v0.106.0): a chunked body's trailer section kept with `proven_http_body_keep_trailers` in every piece size and read back to its three fields (`PROVEN_ERR_INVALID_STATE` before the end, `PROVEN_ERR_OUT_OF_BOUNDS` with room for two); a section larger than its buffer fails the body; none for an empty section or a body with a length; received `Content-Length`, `Set-Cookie` and `Trailer` dropped and taking no room; `proven_http_trailer_allowed` refusing fourteen framing, routing, control, authentication, content and pseudo-fields; `proven_http_write_trailers` byte for byte and read back, a refused name, a CR in a value and no room leaving nothing written.

Failure tip: inspect `http_framing_headers`, `proven_http_body_feed`, the writers and the date functions in `net/src/http.c`.

### `tests/test_unit_http_helpers` - http: URL references, forms, ranges, multipart and authentication

Intent: verify the pure helpers a client and a server need around the codec against the documents that define them, not against themselves.

Sub-checks:

- `proven_url_resolve`: the forty-one normal and abnormal examples of RFC 3986 section 5.4, an absolute reference returned as it is, a base that is not absolute refused, and an output one byte short as `PROVEN_ERR_OUT_OF_BOUNDS`.
- `proven_url_form_append`: separators, `+` for a space, every other byte percent-encoded; a buffer one byte short leaves the length and the bytes before it unchanged.
- Ranges: `Range` written closed and open-ended; twenty-three request values - nine satisfied and clamped, four unsatisfiable (`PROVEN_ERR_OUT_OF_BOUNDS`), two unsupported, eight malformed; `Content-Range` written and parsed back, with an unknown total and with contradictory numbers refused.
- Multipart: the boundary from sixteen bytes is forty header-safe characters; a body of a field and a file is byte for byte as expected; a quote, CR or LF in a name or file name is percent-encoded; an empty name, a bad boundary and a control byte in the type are refused.
- Basic: the RFC 7617 example; a colon in the user name and control bytes refused.
- Digest: challenges parsed from one header value holding several schemes; the strongest algorithm chosen; the answers of RFC 7616 section 3.9.1 (SHA-256 and MD5) and RFC 2617 section 3.5 reproduced exactly; the session variants; a challenge without `qop=auth` or with only unknown algorithms is `PROVEN_ERR_UNSUPPORTED`.
- Digest since v0.105.0: RFC 7616 section 3.9.2's inputs (SHA-512-256, `userhash`, `charset=UTF-8`) answered with SHA-512/256 as FIPS 180-4 defines it - the user name hash and the response as Python's `hashlib` computes them, and `-sess`; the RFC's printed values are of SHA-512 cut to 256 bits and are not used; `username*` for a name with a quote under `charset=UTF-8`, refused without it; `auth-int` with a body and without one (an empty one), and with `auth,auth-int` offered: `auth` without a body, `auth-int` with one.

Failure tip: inspect `proven_url_resolve` and `proven_url_form_append` in `src/proven/url.c`, the range and multipart functions in `net/src/http.c`, and `net/src/http_auth.c`. A Digest mismatch means the answer disagrees with the RFC's own worked example.

### `tests/test_unit_http_multipart` - http: reading multipart bodies, Content-Disposition, several ranges

Intent: verify the multipart reader, `proven_http_content_disposition_parse` and `proven_http_range_parse_list` (v0.105.0) against RFC 2046, RFC 7578 and RFC 9110 sections 14.2 and 14.6.

Sub-checks:

- The boundary from a `Content-Type`: a token, a quoted one with a space and a colon, any `multipart/` subtype, names without case; not multipart or no boundary `PROVEN_ERR_NOT_FOUND`; 71 characters, empty, a trailing space, an escape, a character outside RFC 2046's set, twice, no value `PROVEN_ERR_INVALID_FORMAT`; 70 is the most.
- Bodies written by this library's writers - a field and a file whose bytes hold CR LF and two dashes, and a `multipart/byteranges` body of two ranges - read back to their fields and bytes in every piece size from 1 to 20 and whole; the byteranges writers refuse a range backwards or past the size, a control character, a boundary that needs quoting.
- What RFC 2046 allows: a preamble and an epilogue (a boundary line in it ignored), white space after a boundary, an empty part, a part with no fields, CR, LF and dashes that begin a boundary line and stop short (held across pieces and given back), a boundary after a bare CR.
- Refused: a boundary line followed by other text (RFC 2046 forbids the boundary inside a part; Python's `email` reads such a line as data), a head line that is not a field, a folded one, a bare LF, a head over the buffer and more fields than room (`PROVEN_ERR_OUT_OF_BOUNDS`); a body without its closing boundary is not whole; every prefix of a body and every single-bit change of it is read or refused with a reason; bad arguments.
- `Content-Disposition`: a browser's file part, `filename*` undecoded, an unknown parameter passed over, a type alone; a backslash escape `PROVEN_ERR_UNSUPPORTED`; nothing, no semicolon, an open quote, a name twice, no name `PROVEN_ERR_INVALID_FORMAT`.
- Range lists: two ranges; sorted, touching ones merged, a suffix resolved; overlapping ranges that ask for more than the resource, more ranges than room, another unit `PROVEN_ERR_UNSUPPORTED`; empty list elements; none satisfiable `PROVEN_ERR_OUT_OF_BOUNDS`; malformed ones `PROVEN_ERR_INVALID_FORMAT`; a suffix of nothing and an empty resource unsatisfiable, a suffix longer than the resource all of it.

Failure tip: inspect the multipart reader (`proven_http_multipart_feed`'s held bytes and its head), `proven_http_content_disposition_parse` and `proven_http_range_parse_list` in `net/src/http.c`. Not covered here: bodies from other writers - the private check `docs/checks/http-multipart` reads 300 bodies that Python's email parser agreed with, in eight piece sizes.

### `tests/test_unit_http_cookie` - http: the cookie jar

Intent: verify a cookie is returned to the host that set it, under the path and the transport it was set for, until it expires - and to nobody else.

Sub-checks:

- Store and return for the same host; nothing for another host, a parent or a child of it.
- `Path` matching on segment boundaries; a cookie with no `Path` takes the request's directory; longer paths come first in the header.
- `Secure` cookies are refused when set over plain HTTP and withheld from it.
- Over plain HTTP a cookie may not replace, delete or shadow a `Secure` one of its name (RFC 6265bis 5.7 step 16): the same path, a path under it and a child host are refused; another host and another name are not; once the `Secure` one is deleted over an encrypted connection the name may be set.
- `Max-Age` and `Expires` end a cookie; `Max-Age` wins when both are given; an expired cookie in a `Set-Cookie` deletes the stored one.
- A `Domain` that does not cover the setting host is `PROVEN_ERR_PERMISSION`; one that does is accepted and the cookie stays host-only.
- Replacement by name and path; the count limit evicts the oldest; clear empties the jar.
- Malformed values (no `=`, an empty name, a control byte) are `PROVEN_ERR_INVALID_FORMAT`; an oversized one is `PROVEN_ERR_OUT_OF_BOUNDS`; an output buffer too small is `PROVEN_ERR_OUT_OF_BOUNDS`. The jar is unchanged after each.

Failure tip: inspect `net/src/http_cookie.c`. A cookie returned for a host that did not set it is a leak; the jar is host-only by design.

### `tests/test_unit_sse` - sse: the event-stream parser

Intent: verify the parser gives the events the WHATWG rules give, however the stream is cut into reads.

Sub-checks:

- Data lines joined with LF; LF, CRLF and CR line endings, with a CRLF split across two feeds counted once; comment lines; a field with no colon; exactly one leading space removed.
- `id` kept across events and ignored when it contains NUL; `retry` accepted as digits only; an event with no data not delivered while its id is remembered, and its `retry` too - delivered with the next event, once; a leading byte-order mark skipped.
- Every split of a sample stream into two feeds, and a byte-by-byte feed, give the same events as one feed.
- A line or an event larger than the work memory is `PROVEN_ERR_OUT_OF_BOUNDS`, and every later feed is `PROVEN_ERR_INVALID_STATE`; work memory under 64 bytes is refused.

Failure tip: inspect `proven_sse_feed` in `net/src/sse.c`. A difference between split and whole feeds is state lost between calls.

### `tests/test_unit_http_server` - http: the server

Intent: verify what a client sees on the socket, with handlers on the loop thread and with handlers on a job system: every request answered, every wait bounded, nothing ambiguous let through.

Sub-checks:

- Keep-alive: several requests on one connection; `Date` and `Content-Length` written by the server; a second response to one request is `PROVEN_ERR_INVALID_STATE`; the handler sees the client's address.
- Three requests in one write are answered in order, the body of the middle one not mistaken for a request.
- Request bodies by length and chunked; 20000 bytes read through the 4 KiB window; a body the handler does not read is skipped so that the next request is found.
- Responses in pieces: chunked when the length is unknown, checked against the length when it is known; `HEAD` with the headers and no bytes; `204`; HTTP/1.0 with and without `keep-alive`; `Connection: close` with the last chunk still sent; a response shorter than announced cut off by a close; a silent handler answered `500`.
- A handler's own `Content-Length` is `PROVEN_ERR_INVALID_ARG` and a header value with a line break is refused, after which another response can be sent.
- `Expect: 100-continue`: the interim response is sent when the handler first reads, before any body byte (job-system model), and not at all when the handler refuses - the connection is then closed without waiting for a body.
- Eleven requests refused before any handler runs, each with its status and a close: missing or duplicate `Host`, bare LF, a space before the colon, a length with chunked, two lengths, a negative length (`400`); another version (`505`); another transfer coding (`501`); an oversized announced body (`413`); too many fields (`431`). A head that never ends is `431` at the limit; a chunked body past the limit and malformed chunk framing are `413` and `400`, reported to the handler's read.
- Timeouts: half a head is `408` after `head_timeout_ms`; a silent connection and an idle one are closed with nothing sent; half a body is `408` with `PROVEN_ERR_TIMEOUT` to the handler; a client that leaves mid-body is `PROVEN_ERR_RESET`.
- `linger_ms`: after an answer that ends the connection the server's side is closed at once, what the client goes on to send is not answered, and the connection is still counted until 1300 ms have passed - the configured time, not the default second.
- `max_connections` of two holds a third client in the backlog until one leaves; a fifth listener is `PROVEN_ERR_OUT_OF_BOUNDS`.
- With a job system: two handlers are inside at the same time, and a connection handed back by a worker carries the next request.
- `stop` from a handler makes `run` return; `destroy` with a handler still running on a worker returns only after it.
- Three hundred connections at once, in both models: each is answered, all are held open together, another connection is served while they sit idle, none is closed before `idle_timeout_ms` has passed since it was last heard from, and every one is then closed by its own timer with nothing more sent.
- A full job queue: eight held requests against one worker and a queue of two - those that do not fit are answered `503` with a close, the rest are served once the worker is free, and every one is answered.
- The graceful end (`proven_http_server_shutdown`). From a handler on the loop's thread: its answer goes out with `Connection: close`, `run` returns `PROVEN_OK`, `proven_http_server_drained` says so, and a second shutdown is `PROVEN_ERR_INVALID_STATE`. With workers and four connections - answered and idle, a 150 ms handler, half a request head, a handler that outlives the 2000 ms deadline: the idle one is closed at once, a new connection is refused, the other requests are answered with `Connection: close`, and at the deadline the shutdown is over with `PROVEN_ERR_TIMEOUT` while the running handler keeps its connection; its answer still arrives, and `destroy` waits for it.

Failure tip: inspect `net/src/http_server.c`: `sv_service` for the refusal ladder, `sv_run` for what follows a handler, `proven_http_server_poll` for readiness and deadlines, `sv_job` and `sv_collect_done` for the hand-back between threads. Run under ThreadSanitizer when the job-system half fails alone. Responses are read with this library's own codec, so this test does not show agreement with another implementation.

### `tests/test_unit_http_client` - http: the client

Intent: verify the client against this library's server on another thread, and against scripted peers for what an origin server cannot play: a proxy, a SOCKS5 relay, a server that closes a kept connection.

Sub-checks:

- Configuration refused at creation: no allocator, a proxy scheme other than `http` and `socks5`, a control byte in a credential.
- A `GET` read two bytes at a time and then to `PROVEN_ERR_EOF`; `404` and `204` as responses; requests refused before anything is sent - a relative URL, another scheme, `https` without `tls_wrap`, the four headers the client owns, a line break in a header value, a space in a URL - with the server's request count unchanged; `PROVEN_ERR_REFUSED`; deterministic resolver failures (`EAI_NONAME` -> `PROVEN_ERR_NOT_FOUND`, `EAI_AGAIN` -> `PROVEN_ERR_TIMEOUT`) via the internal test hook.
- Reuse: two requests from one source port; a response finished unread is not reused; a client that keeps no connections uses a new one each time; a kept connection the server closed costs one replay on a new connection.
- Bodies: a form from memory with `Content-Length`; 40000 bytes from a stream sent chunked; both at once refused; a `POST` with no body; `HEAD`; a 300000-byte body the server refuses by its length is answered `413` and the client receives that answer rather than a reset.
- Responses: fifty chunks; a body shorter than announced is `PROVEN_ERR_RESET` after the bytes that came; `read_all` with a limit above and below the size; a head past `max_head_bytes`.
- A server that stops mid-body costs `io_timeout_ms`; `103 Early Hints` is skipped; a server that sends twelve interim responses and no final one is `PROVEN_ERR_INVALID_FORMAT` at the ninth, without waiting for a timeout.
- Redirects: three hops followed, the sixth returned at a limit of five; eight method-and-status rows of RFC 9110 with the body and `Content-Type` kept or dropped; relative `Location` values with dot segments resolved and fragments dropped; a `307` for a stream body returned and a `303` followed; a redirect to `ftp` returned; `Authorization` and `Cookie` withheld from another origin and sent to their own.
- Challenges: nothing volunteered; Basic answered in two requests; Digest preferred when both are offered and verified by the server's own computation, query included; a stale nonce answered in three; a challenge after a cross-origin redirect not answered; a wrong password costs two requests for either scheme.
- A cookie jar filled from `Set-Cookie` with a foreign `Domain` dropped; the caller's own `Cookie` header replaces the jar's. A `206` with its `Content-Range`, and a `416`. An event stream read seven bytes at a time into three events.
- The TLS seam: an `https` URL wrapped once for its host and reused without wrapping again; not shared with `http` to the same port; a redirect from `https` to `http` returned; a refusing wrap is `PROVEN_ERR_UNTRUSTED` with nothing sent.
- Proxies: an HTTP proxy sent the absolute URL without its fragment and without the URL's own user and password (RFC 9110 section 4.2.4), with `Proxy-Authorization`; a `CONNECT` tunnel to `host:443` with TLS begun inside it for the origin's name and the proxy's credentials not sent through it; a `407` as `PROVEN_ERR_PERMISSION`; SOCKS5 negotiated byte for byte per RFC 1928 and RFC 1929 with the host as a name; a SOCKS5 refusal as `PROVEN_ERR_REFUSED`. Since v0.105.0: a proxy that answers a plain request with a Digest `407` (and closes) is asked again on a new connection with `Proxy-Authorization: Digest` - the absolute URL as its `uri`, the response the same function computes from what was sent, no Basic; one that answers `CONNECT` with a `407` offering Basic and SHA-512-256 Digest, with a body, is asked again on the same connection with Digest for the authority and the tunnel is made, with nothing of it inside; the proxy URL's percent-encoded user and password decoded. A `POST` the origin answers with a SHA-512-256 `auth-int` challenge is answered over its body, as the origin's own computation checks.
- `no_proxy`: a name in the list, a name under it, an entry with a leading dot, an entry in another letter case and an IPv6 address in brackets are not sent to a proxy that answers, while a name that only ends in the same letters is - and is the first request that proxy sees; seven lists against a proxy that is not there, with the origin an address: the address itself and `*` reach the origin, the tail of the address, with a dot or without, and an empty list do not.
- `Expect: 100-continue`: against a peer that notes what arrives before its `100`, nothing of the body does and all of it follows, with the field written once although the caller wrote it too; a peer that answers `417` receives no body byte, from memory or from a stream that is then unread, and sees the connection closed although its answer allowed keeping it; this library's server lets a body from memory and one from a stream through; a request without a body does not ask; a peer that says nothing gets the body after `expect_timeout_ms`.
- An answer before the body is all sent: a peer that answers `413` and closes with 8 MiB still coming - on Linux the call returns that `413` and its body, elsewhere that or an error; a peer that closes the same way without a word is an error, and not a timeout.
- Trailers (v0.106.0): a PUT from a stream with an `X-Sum` trailer, read by the blocking server after the body with `proven_http_exchange_trailers` and answered chunked with `proven_http_exchange_end_trailers` (after a refused `Content-Type` trailer was turned away without ending the response); the response's trailers not there before its end and read with `proven_http_client_trailers` after it; trailers with a body in memory and a field that may not be a trailer `PROVEN_ERR_INVALID_ARG`; a response with a length has none.

Failure tip: inspect `net/src/http_client.c`: `proven_http_client_send` for redirects and challenges, `cl_exchange` for what is written, `cl_connect`, `cl_http_tunnel` and `cl_socks5` for proxies. The proxy targets are under `.invalid`, so `PROVEN_ERR_NOT_FOUND` means the client resolved a name it should have handed to the proxy.

### `tests/test_unit_http_client_h3` - http: the client, speaking HTTP/3

Intent: verify the blocking client asked for HTTP/3 (RFC-0034) against the event-driven server on another thread, over real UDP on loopback, with a second server over TCP only.

Sub-checks:

- Refused: a client with `http3` and no TLS configuration, or one that does not offer `h3`; `http3_fallback` without `http3`; a request asked over HTTP/3 on a client without it (`PROVEN_ERR_INVALID_ARG`), through a proxy (`PROVEN_ERR_UNSUPPORTED`), to an `http` URL (`PROVEN_ERR_INVALID_ARG`), with `upgrade` (`PROVEN_ERR_UNSUPPORTED`).
- A GET answered over HTTP/3 (the server sees protocol 3); 100,000 bytes from memory and 50,000 from a stream echoed whole; 300,000 bytes read a kilobyte at a time, whole and in order, then `PROVEN_ERR_EOF`.
- Above the exchange: a redirect within the origin followed over HTTP/3; a redirect to another origin followed there over TCP (HTTP/1.1 through `tls_wrap`); a Basic challenge answered; a cookie set and sent back; a gzip body decoded.
- Every request above on one QUIC connection; to a server that lets an idle connection go after 300 ms, a second request 1.5 s later is answered on a new one; an answer that does not come is `PROVEN_ERR_TIMEOUT` after `io_timeout_ms` and within `connect_timeout_ms` and `io_timeout_ms` together.

Failure tip: inspect the HTTP/3 part of `net/src/http_client.c`: `cl_exchange_h3`, `cl_h3_next`, `cl_h3_pump`, and the `use_h3` choice and redirect branch of `proven_http_client_send`.

The suite is a skip in a build with `PROVEN_NO_HTTP3`.

### `tests/test_unit_ws` - ws: the WebSocket codec

Intent: verify the codec against RFC 6455's own examples and against the rules it gives a receiver, with the result independent of how the stream is cut.

Sub-checks:

- Handshake: the key and accept value of section 1.3; five malformed keys refused with nothing written; a made key is the Base64 of its bytes. The RFC's request is an upgrade; twelve requests classified (`NOT_FOUND` for no or another upgrade, `INVALID_FORMAT` for the wrong method, HTTP/1.0, no `Connection: Upgrade`, a missing, repeated or short key, no version; `UNSUPPORTED` for another version); subprotocols offered compared exactly. Ten responses judged, among them a wrong accept value, a subprotocol that was not offered, and an extension.
- `proven_ws_check_origin`: the RFC request's origin is in a list of three and in one written in capitals; five near misses (another port, a shorter name, a final slash, a part of the scheme) are `PROVEN_ERR_PERMISSION`, as are a list cut short and an empty one; no request or a count with no list is `PROVEN_ERR_INVALID_ARG`; seven requests - no `Origin` and a field that only ends in it (`NOT_FOUND`), the field name in another case (`PROVEN_OK`), `null`, an empty value against an empty entry, two fields, two origins in one field (`PERMISSION`).
- Frame headers: the eight examples of section 5.7 parse to the RFC's fields, every proper prefix from an exact-size buffer is `PROVEN_ERR_NEED_MORE`, and the writer reproduces the bytes; the masked `Hello` unmasks, and masking in two pieces with the offset equals masking in one. Ten lengths at the edges of the three encodings, masked and not, written in shortest form and read back, with one byte short `PROVEN_ERR_OUT_OF_BOUNDS`. Twenty-seven malformed headers refused: the first reserved bit where it may not be (a continuation, a close, a ping) and the other two anywhere, the ten undefined opcodes, fragmented and long control frames, four lengths not in shortest form, a top bit set. The writer refuses four frames the parser would.
- Close: sixteen codes that may be sent and thirteen that may not; payloads written and read back; no status as an empty payload; refusals for a reason without a code, an unsendable code, 124 bytes of reason, a reason that is not UTF-8, a small buffer; a one-byte payload and code 1005 on the wire.
- Decoder, both directions: a conversation - a message, a fragmented message with a ping and an empty fragment inside, 300 binary bytes, two kinds of empty message, text cut inside a character, a pong, a close - decoded whole, split in two at every byte, and one byte at a time from exact-size copies, with identical transcripts. Bytes after a close frame are `PROVEN_ERR_EOF`.
- Decoder refusals, each however it is cut: twenty-seven streams - wrong masking for the direction, continuation with nothing open, a new message inside an open one, eight close-payload violations, a close reason and eight texts that are not UTF-8 including a character broken across fragments, the message limit whole and across fragments - each with `INVALID_FORMAT`, `INVALID_ENCODING` or `OUT_OF_BOUNDS` as its close code requires. The same bytes pass as binary; the limit is exact and control frames are not counted; an error is repeated and consumes nothing.
- 3000 generated conversations: random messages, fragmented at random with pings between fragments, masked or not, decoded from random pieces - every byte, every message end and every ping accounted for, and no call that consumes nothing and reports nothing.
- Over HTTP/2: a request as the event-driven server presents an extended CONNECT (CONNECT, `:protocol` first) for `websocket` in any case and version 13 is a WebSocket request with an empty key; another protocol is not one; version 8 is unsupported; no version is malformed; `:protocol` anywhere but first is an ordinary CONNECT.

Failure tip: inspect `net/src/ws.c`: `proven_ws_frame_parse` for header rows, the checks after the header in `proven_ws_decoder_feed` for stream rows, `ws_text_feed` for UTF-8 across pieces. The refusal tables follow the categories of the Autobahn test suite; the suite itself was not run.

### `tests/test_unit_ws_conn` - ws: connections

Intent: verify WebSocket connections end to end on loopback - this library's two ends with each other in both handler models of the HTTP server, and each end against a peer that breaks the rules.

Sub-checks:

- A conversation: connect with two subprotocols offered and one selected; text and binary echoed at eleven sizes from 1 to 70000 bytes, across the three length encodings and both the 4 KiB send buffer and the 16 KiB read buffer; text beyond ASCII; text that is not UTF-8 and a 126-byte ping refused before sending; a message sent in fragments with a ping inside and a character cut between two of them, received as one, with the pong counted; `PROVEN_ERR_TIMEOUT` at the deadline leaving the connection usable; the close handshake, twice, with the code echoed, `INVALID_STATE` for a later send and `EOF` for a later receive, and the server's end seeing code 1000.
- Messages the server starts: text, 70000 binary bytes, three fragments with a ping between them reassembled; the server's close as `PROVEN_ERR_EOF` with code 1001 and its reason; the server's close completing because the client answered it.
- The message limit: exactly the limit passes; one byte more is `PROVEN_ERR_OUT_OF_BOUNDS`, repeated by every later call, and the sender is sent 1009.
- Hand-off: the handler gives the connection to another thread and returns; three ordinary HTTP requests are served while the WebSocket is open, and it still echoes afterwards.
- No WebSocket there: a 404 as `PROVEN_ERR_REFUSED` with the status reported; a server selecting a subprotocol nobody offered gets `PROVEN_ERR_INVALID_ARG` and may still answer; `wss` without `tls_wrap` as `PROVEN_ERR_UNSUPPORTED`; argument errors; a plain GET to an endpoint is `PROVEN_ERR_NOT_FOUND` to accept with nothing sent.
- A raw client: the 101 carries the accept value of RFC 6455 and names no subprotocol or extension; a frame sent in the same write as the handshake is echoed, unmasked; a ping gets its pong; a close gets a close with the same code and then the connection ends. Five violations answered with close 1002, 1007 or 1009 (the last for a frame only announced); a frame past the limit with 60000 bytes of its payload already sent, whose 1009 must still arrive - the run on Windows is what checks this, since Linux loopback tends to deliver a close that a reset should have destroyed; a reserved bit; a client that vanishes as `PROVEN_ERR_RESET` with 1006; three bad handshakes as 426 naming version 13, and 400.
- A scripted server: a wrong accept value and an unrequested extension fail the connect; a frame in the same read as the 101 is received; what the client sends is a masked frame; a masked frame and invalid UTF-8 from the server end the connection with a masked close of 1002 and 1007; a server that never answers a close costs `close_timeout_ms`.
- Over a socket pair, with no handshake: both directions, the getters on an open connection, and destroy without close seen by the peer as `PROVEN_ERR_RESET` with 1006.

- Pings on silence (v0.104.0), over a socket pair whose other end is read and written by hand, with a 150 ms interval and a 300 ms timeout: a receive of 250 ms times out as asked and a masked empty ping arrived during it, after at least 140 ms; a pong is counted and the next receive times out as asked with a second ping; a message between pings is delivered; then a peer that answers nothing is given up after 400 to 2,000 ms - `PROVEN_ERR_RESET`, 1006 - long before the caller's 5 s.
- A cap on upgraded connections (v0.104.0): a server with `max_upgraded` 2 takes two WebSockets that its handler keeps, refuses a third with `503` while the handler sees `PROVEN_ERR_BUSY`, takes the next once the server's end of one is closed, and the two left are closed after the server is destroyed (clean under ASan and TSan).

Failure tip: inspect `net/src/ws_conn.c`: `wc_pump` for receiving, `wc_send_frame` for sending, `wc_fail` for the close sent on a violation; and `proven_http_exchange_upgrade` and `proven_http_client_upgrade` for the hand-over. Both ends share one codec, so this test does not show agreement with another implementation. Run under ThreadSanitizer when only the job-system half fails.

### `tests/test_unit_u16str` - U16 strings

Intent: verify optional UTF-16/code-unit string support and its append policies.

Sub-checks:

- Creates and destroys a U16 string.
- Appends code units into fixed capacity.
- Confirms atomic append failure leaves content and length unchanged.
- Confirms partial append writes the count that fits and reports out-of-bounds.
- Confirms growable append reallocates and completes the write.

Failure tip: inspect `src/proven/u16str.c` and `include/proven/u16str.h`. Treat U16 values as UTF-16 code units, not Unicode scalar values. Check `PROVEN_NO_U16STR` guards if the failure is compile-time.

### `tests/test_unit_u16str_views` - u16str views: the wide-string vocabulary

Intent: verify the 16-bit view vocabulary (RFC-0044, v0.112.0) against u8str.h's view rules, as code holding Win32 wide strings uses it in place of wcslen, wcscmp, wcsstr, wcstok, wcstoul and wcsncpy.

Sub-checks:

- Length and views: `proven_u16_cstr_len` and `proven_u16str_view_from_cstr`, NULL as empty; on Windows a `const wchar_t *` passed without a cast under `-Werror`.
- Equality and order: eq, an ill-formed view as empty, cmp by unsigned unit with a prefix first; the ASCII case-insensitive eq, cmp, starts_with and ends_with matching only 'A'-'Z' with 'a'-'z' (not '@' with '`', not U+00C4 with U+00E4); `proven_u16_ascii_lower`.
- Search: find from an offset, an empty needle at its start, a start past the end finding nothing; find_last with overlap and an empty needle at the end; the unit searches both ways; contains; slice clamping and its {NULL, 0}; trim of the six ASCII units only (not U+00A0); remove_prefix and an absent suffix left alone.
- Splitting: "a,,b," into four fields with the empty ones kept, "" as one field; tokens over ";; a;b ;" giving "a" and "b", two copies of an iterator running apart, an empty set giving the whole, only separators giving none.
- Integers: u64, i64, u32 and i32 at their limits and one past; no sign on unsigned, no whitespace, the whole view with `used` NULL and a prefix with it; hex with and without 0x, "0xg" read as 0; bases other than 10 and 16 refused; `*out` untouched on error.
- `copy_to`: a fit, a cut at a unit (a surrogate pair cut too) with OUT_OF_BOUNDS with no terminator written, `cap` 0, an empty view; `proven_u16str_as_view` of an owned string and of NULL.

### `tests/test_unit_unicode` - Unicode case and classes

RFC-0061's `unicode.h`, and NFC and NFD (D-56, v0.134.0). A private check compares every code point and 184,005 texts with a second reading of the Unicode Character Database; another (`unicode-norm`) runs the two forms over the whole of NormalizationTest.txt 18.0.0 (20,171 lines, 1,112,064 code points, 0 failures).

Sub-checks:

- Every code point: digests of the seven classes and of the lower, upper, title and fold mappings, 0 to 0x10FFFF; surrogates and values past the end are in no class and themselves; a few by name.
- Text: mappings to several code points, past the BMP; the final sigma (after a letter and before none, past an apostrophe, beside a letter that is case-ignorable too); Turkic and Lithuanian rules with their contexts; folding.
- Comparing: one to three code points folded, nothing normalized, a malformed byte equal to itself only, NULL.
- Memory: malformed text leaves the string as it was; its own text, NULL and unknown rules are refused; a borrowed buffer to its last byte; no memory; text cut at every byte under three rules; every code point at most three times its length; 300,000 sigmas and combining dots.
- Normalization, every code point: digests of NFC and NFD of each code point and of the two checks' answers, 0 to 0x10FFFF, from a reading of the UCD outside the library.
- Normalization, NormalizationTest.txt: 982 of its lines (`tests/normalization_sample.h`) under UAX #15's invariants for NFC and NFD (c2 = NFC(c1, c2, c3), c4 = NFC(c4, c5), c3 = NFD(c1, c2, c3), c5 = NFD(c4, c5)), with `proven_u8str_view_is_nfc` and `_is_nfd` agreeing with the conversion on every column.
- Normalization, text: jamo L V T to a syllable and back, an LV syllable and a T jamo; marks out of order (an acute and a dot below), a precomposed letter taking a mark, a composition past a mark of lower class; the angstrom sign (a singleton), an excluded composite, two starters that compose (Oriya o); a mark with nothing before it, the empty text, ASCII; 100,000 marks of two classes by turns after one letter, put in order (a merge, not a quadratic sort).
- Normalization, memory: malformed text refused with the string as it was and in neither form; its own text and NULL refused; a borrowed buffer too small; no memory at each request in turn (NOMEM, nothing appended, then the whole text); text cut at every byte in both forms.

Failure tip: inspect `src/proven/unicode_class.c`, `unicode_case.c`, `unicode_text.c`, `unicode_norm.c`; the tables are `scripts/generate_unicode_tables.py`'s.

### `tests/test_unit_utf` - UTF-8 and UTF-16 transcoding

Intent: verify `utf.h` converts every scalar value exactly in both directions, refuses malformed input without writing, and tells input cut mid-character apart from malformed input.

Sub-checks:

- Known text (ASCII, a two-byte letter, Hangul, an emoji that becomes a surrogate pair) converts to the expected units and back, with the size functions agreeing.
- Every scalar value U+0000..U+10FFFF (minus the surrogates) round-trips against a reference encoding.
- UTF-8 validity agrees with an independent code-point formulation over every 1-, 2- and 3-byte input and a sweep of 4-byte inputs; UTF-16 validity agrees with the surrogate rules over every unit alone and before every kind of neighbour. Planted defects in the lead-byte table and the surrogate checks were each caught before the test was trusted.
- `proven_utf8_decode_next` agrees with the same reference over the same inputs: its verdict, its step length (the maximal subpart for malformed input, computed by the reference as the longest prefix it still calls a valid start) and, for a character, a code point whose reference encoding is exactly the bytes consumed. A walk through mixed text visits every byte once and ends exactly at the end. A planted off-by-one in the maximal subpart was caught.
- The malformed forms the standard names (overlong, encoded surrogate, above U+10FFFF, stray continuation, bad lead, bad continuation) stop the conversion exactly where they start.
- Input cut mid-character is `PROVEN_ERR_NEED_MORE` in the partial forms and `PROVEN_ERR_INVALID_ENCODING` in the whole forms; a trailing high surrogate likewise.
- A full output never receives half a character; the atomic forms write nothing on refusal.
- The grow forms append, and roll back length and data on malformed input, aliasing input, and an allocator that fails mid-way.
- One code point out and a whole text checked (RFC-0022, v0.76.0): `proven_utf8_encode_one` writes every value from 0 to 0x110010 - each scalar value as the reference does, decoding back through `proven_utf8_decode_next` to the same value and length; the 2,048 surrogates, everything past U+10FFFF and 0xFFFFFFFF give 0 and write nothing; each length boundary. `proven_utf8_validate` agrees with the reference, verdict and first bad offset, over every input of one and two bytes and every seventh of three; NULL with size 0 is valid, with a size `PROVEN_ERR_INVALID_ARG`; a character cut off at the end is malformed at its first byte.

- Lossy forms (v0.112.0): UTF-16 with a lone high, a lone low, a high before a non-low and a high at the end gives one EF BF BD each and a pair converted, with the size and a buffer a byte short (nothing written); UTF-8 with C0, E2 82, ED A0 80 and a cut F0 9F 98 gives one U+FFFD per maximal subpart (three for the encoded surrogate) and one for the cut end; well-formed text as the strict form. On Windows, `WideCharToMultiByte` with no flags gives the same bytes (asserted) and `MultiByteToWideChar`'s answer is logged.
- Overlapping buffers and overflow (B-046): all six fixed-buffer converters (`proven_utf8_to_utf16`, `proven_utf16_to_utf8`, `_lossy`, `_partial`) refuse byte overlap between `src` and `[out, out + out_cap * sizeof(elem))` - including exact-base, `+1`, unused capacity tail, last-byte tail, malformed overlapping input, and `written == NULL` - with `PROVEN_ERR_INVALID_ARG` and `out` untouched; allow adjacent non-overlapping buffers in both orders and empty ranges sharing a pointer; and return `PROVEN_ERR_OVERFLOW` on `proven_u16` byte-size overflow (with NULL pointer checks still running first as `PROVEN_ERR_INVALID_ARG`).

Failure tip: inspect `src/proven/utf.c`. A validity mismatch is a hole in the lead-byte range table (Unicode table 3-7); a rollback failure leaves the destination longer or unterminated.

### `tests/test_unit_u8str_mutation` - U8 string mutation

Intent: verify U8 string search, slicing, replacement, insertion, removal, and the three append policies: atomic fixed-capacity, partial fixed-capacity, and growable.

Sub-checks:

- Finds substrings from different offsets and reports `PROVEN_INDEX_NOT_FOUND` for missing needles.
- Checks starts-with, ends-with, and slice equality.
- Performs same-length, shrinking, and growing `replace_at` operations.
- Inserts and removes byte ranges.
- Replaces the first matching substring.
- Confirms fixed-capacity append fails atomically when full.
- Confirms partial append writes as many bytes as possible and reports the written count.
- Confirms growable append reallocates and completes the operation.

Failure tip: inspect `src/proven/u8str.c`. For failures after a reallocation path, assume saved views or C-string pointers are stale unless proven otherwise. For fixed-capacity failures, check whether the operation is documented as atomic or partial.

### `tests/test_unit_u8str_split` - splitting a view

Intent: verify `proven_u8str_view_split` / `_split_next` against RFC-0005 table 4.1 and its properties.

Sub-checks:

- Every row of table 4.1: `"a,b,c"` is three fields; no separator is one field; leading, trailing and doubled separators keep empty fields; `""` and a null view are one empty field; a multi-byte separator; leftmost non-overlapping matching (`"aXXXb"` on `"XX"`); empty and null separators yield the whole input once; an ill-formed source is one empty field; NULL arguments yield nothing and consume nothing; a well-formed separator reads back as passed.
- Over 50,000 random inputs: field count equals non-overlapping occurrences + 1 (for a non-empty separator), every field lies inside the source, and an iterator copied part-way continues exactly as the original. Case, field and fork counts are printed so a vacuous pass is visible.

Failure tip: inspect `proven_u8str_view_split_next`; its four steps must stay in RFC-0005's order. A count one short is the dropped tail; a count at the cap is a non-terminating iterator.

### `tests/test_unit_u8str_view_cmp` - view ordering

Intent: verify `proven_u8str_view_cmp` is the order RFC-0005 section 3.4 defines, and `_cmp_ptr` sorts with it.

Sub-checks:

- Table 4.4 and each row's mirror: bytewise, unsigned (`"\xFF"` after `"a"`), a prefix first, embedded NUL as data, ill-formed views as empty.
- Over every string of length 0-3 on `{00, 'a', FF}`: antisymmetric, transitive, and zero exactly when `proven_u8str_view_eq` says equal.
- `proven_array_sort` with `proven_u8str_view_cmp_ptr` sorts an array of views into that order.

Failure tip: a wrong sign on the `\xFF` row is signed comparison; on the prefix rows, the length tie-break.

### `tests/test_unit_u8str_view_ops` - view trim, affixes, reverse search and well-formedness

Intent: verify RFC-0005 tables 4.2, 4.3 and 4.5 row for row, asserting empty results by size, never by pointer.

Sub-checks:

- Trim removes exactly the six ASCII whitespace bytes from the chosen ends, leaves interior whitespace, does not treat a UTF-8 no-break space as whitespace, and treats ill-formed input as empty.
- Prefix and suffix removal return the view unchanged when the affix is absent or longer, and empty when it is the whole view.
- `find_last` counts overlapping occurrences (`"aaa"`/`"aa"` is 1), answers `size` for an empty needle and `NOT_FOUND` otherwise; `contains` equals `find != NOT_FOUND` on every row.
- `is_well_formed` is false only for `{NULL, n > 0}`, and true for an out-of-range slice.
- ASCII case-insensitive equality and prefix (RFC-0022, v0.76.0): every pair of bytes, alone and inside longer views, equal exactly when they fold to the same byte with 'A' to 'Z' folded and nothing else ('@', '[', '`', '{' and bytes from 0x80 match only themselves); different lengths, empty views and NULL with size 0; a prefix that is empty, longer, the whole string, or differs in its last byte. `proven_u8str_view_from_bytes` points at the bytes it was given.

Failure tip: inspect the view vocabulary at the end of `src/proven/u8str.c`. `find_last` at scale is `test_differential_find_last_oracle`.

### `tests/test_unit_float_bits` - float bit extraction

Intent: verify the internal float bit helpers preserve raw IEEE-754 bit patterns for f32 and f64 values, including signed zero, infinities, and NaN payloads.

Failure tip: inspect float/src/decimal_input.c if the raw byte-copy helpers stop matching the object representation.

### `tests/test_unit_float_exact_range` - float exact-range backend

Intent: verify representative exact-range decimal spellings keep their documented bit patterns without the host strtod fallback.

Failure tip: inspect fmt/src/scan_float.c and the shared float decimal helper if the exact-range backend falls back to host strtod or the corpus drifts.

### `tests/test_unit_float_f32_boundaries` - float32 boundary neighbors

Intent: verify the float32 upgrade and shortest corpora pin the ULP-adjacent neighbors around FLT_MIN and FLT_TRUE_MIN so the parser-driven backend keeps the documented boundary spellings.

Failure tip: inspect tests/test_differential_float_corpus_f64.c and tests/test_unit_float_shortest_roundtrip.c if a float32 boundary-neighbor corpus value disappears or changes spelling.

### `tests/test_unit_float_format_policy` - float format policy scaffold

Intent: verify the new float format policy seam preserves the current simple formatter behavior, rejects unsupported shortest-mode requests, and reports invalid inputs clearly. Check exact output capacities and the guard byte after alternate scientific output.

Failure tip: inspect float/src/float_format.c and float/include/proven/float_format.h if the policy dispatch or fixed formatter helper regresses.

### `tests/test_unit_float_parse_api` - float parse API

Intent: verify the public ASCII float parser and strtod-like wrapper expose consumed-length, endptr, and range signaling over the shared exact backend, and read hexadecimal floats as C's strtod does.

Failure tip: inspect float/include/proven/float_parse.h, float/src/float_parse.c, and float/src/decimal_input.c if the public parser seam or wrapper contract drifts.

### `tests/test_unit_float_env` - the floating-point environment as a value

Intent: verify float_env.h (RFC-0058 D-18): arithmetic and conversions in each rounding direction with the five IEEE exceptions as flags.

Sub-checks:

- Tables in every direction: 1/3, overflow to infinity or the largest finite, the smallest subnormal from half of it (underflow and inexact), the signs of exact zero sums, divide by zero, invalid, rint, nearbyint (no inexact raised) and to_i64 of +-2.5, out of range, narrowing, from_i64; a NULL env is nearest-even.
- On x86-64: 300,000 operations of each format - add, sub, mul, div, fma (where the processor has FMA), sqrt, rint, narrowing - in random directions against the processor with its rounding mode set (MXCSR), result bits (NaN bits excepted) and all five flags.

Failure tip: inspect `math/src/float_ops.c`: `f_pack_env` (the direction, the overflow value, tininess after rounding), the special cases of the `f_soft_*_env` functions, `f_rint_env`.

### `tests/test_unit_complex` - complex: C's complex.h as a pair of values

Intent: verify complex.h (RFC-0058 D-20): the elementary functions of a complex number, binary64 and binary32, with C23 Annex G's special values and the same bits on every target. No libm, no MPC: the accuracy against GNU MPC is a private check.

Sub-checks:

- Annex G's special values: 154 rows of G.6 as bits (exp, log, sqrt, sinh, cosh, tanh, asinh, acos, acosh, atanh, and sin, cos, tan, asin, atan through them), the unspecified signs as the manual lists them; each row again in binary32.
- Arithmetic and exact results: (3 + 4i)(1 - 2i) = 11 - 2i and back by div, |3 + 4i| = 5, sqrt(-4) = 2i and sqrt(-3 + 4i) = 1 + 2i exactly, an infinite operand of mul giving an infinite result, (-0 + i)(1 + 0i) keeping its -0, (1 + i) / 0 and (1 + i) / inf, a product overflowing only its own part, conj and proj, exp(i pi), log near |z| = 1 not losing its real part, z^0 = 1 for a NaN z, binary32's product and |5 + 12i|.
- The same bits everywhere: an FNV hash of each function's result bits over 400 fixed inputs of every kind (zeros, infinities, NaNs, subnormals, the extremes, around 1), the 15 functions with mul, div, pow, abs and arg, both formats, against the hashes taken on x86-64 (`tests/test_unit_complex_hashes.h`).

Failure tip: inspect `math/src/complex.c`: the first-quadrant special branches of the function named, `cx_out`, and the formula of its finite case; a hash that differs means this target computes a function differently from x86-64.

### `tests/test_unit_float_ops` - float_ops: binary64 operations with the same bits everywhere

Each function of `float_ops.h` (RFC-0054) against a table of bits and against a reference computed another way on random inputs. No libm: the build does not link it.

- Classifying: `is_nan`, `is_inf`, `is_finite` on 11 patterns (both zeros, subnormal, largest, both infinities, quiet, signalling and negative NaNs, all ones); the bits go both ways unchanged.
- Sign: `fabs` and `copysign` change the sign bit only - a signalling NaN stays signalling - and take the sign of a zero and of a NaN.
- Square root: a table of 17 (both zeros, infinities, negatives to `0x7FF8000000000000`, NaNs quieted with their payload, 4, 2, the smallest and largest subnormal, the smallest normal, the largest double, the double below 1) for `proven_float_sqrt` and for the integer root; 300,000 random roots, the instruction against the integer root bit for bit (on a target without the instruction, the integer root alone); the integer root of k*k is k for 28,572 k.
- Integral values: tables for `trunc`, `floor`, `ceil`, `round` (halves away: 2.5 to 3, -0.5 to -1, 2^52 - 0.5 to 2^52) and `rint` (halves to even: 2.5 to 2, 3.5 to 4, -0.5 to -0), signed zeros, the smallest subnormal, infinities and NaNs; 300,000 random values below 2^52 against references by conversion to int64 and by the 2^52 rounding trick.
- Smaller and larger: a number wins over a quiet or signalling NaN; two NaNs give the first, quieted; -0 below +0 in either order; 200,000 random pairs as the comparison says.
- fmod: an infinite x or a zero y makes the NaN; NaNs come back quieted; `fmod(-5, 3)` is -2 and `fmod(5, -3)` 2; exact multiples give a zero of x's sign; an infinite y gives x; subnormal operands and results; 200,000 random integers below 2^52 times one power of two (2^-600 to 2^600) against the integer remainder.
- Exponents: `frexp` of zeros, infinities and NaNs is the value and 0; of 1 and of -2^-1074; `ldexp` into the subnormals rounds once, halves to even; overflow to infinity; exponents of `INT32_MIN` and `INT32_MAX`; 200,000 random `ldexp` against one multiplication by the power of two, and `frexp` undone by `ldexp` with the fraction in [0.5, 1).
- int64: `from_i64` of 0, `INT64_MIN`, `INT64_MAX` (to 2^63), 2^53 + 1 and 2^53 + 3 (to even); `to_i64` refuses NaN, 2^63 and -inf without writing, takes -2^63 and the largest double below 2^63, truncates toward zero, refuses a null out-parameter; 300,000 random values each way against the compiler's conversions.
- RFC-0058's exact functions by tables of bits: `remainder` and `remquo` (ties to even, the zero's sign, the invalid cases), `nextafter` and binary32's `nexttoward` toward a binary64 that lies between two floats, `modf`, `ilogb`, `logb`, `fdim`, `round_to_i64`/`_i32` and `rint_to_i64`/`_i32` (C's llround, llrint, lround, lrint) at the ends of their ranges; 300,000 random pairs for `remainder` against `fmod`.

### `tests/test_unit_float_arith` - float_arith: binary64 and binary32 arithmetic with the same bits everywhere

RFC-0055's functions of `float_ops.h` by tables of bits, then the integer implementation against this host's instructions bit for bit. No libm.

- Which path: on x86-64 add, sub, mul, div and the square root of both formats take SSE, and fma the instruction only in a build with FMA; with `PROVEN_FLOAT_SOFT=1`, the integers for all.
- Specials: invalid operations (inf - inf, 0 * inf, 0 / 0, inf / inf, fma's 0 * inf and inf - inf) make `0x7FF8000000000000`; a NaN operand comes back the first in argument order, quieted, sign and payload kept (sub does not flip it); the zeros' signs; overflow to infinity; ties to even at the smallest subnormal; binary32's `0x7FC00000`.
- Against the instruction: add, sub, mul and div of both formats, 400,000 pairs each, weighted to the edges (a few significant bits, exponents near each other, the subnormals, the largest, around 1, infinities, NaNs and zeros); the integers and the public function both equal SSE's result, a NaN by the rule.
- Exact quotients and ties: 200,000 built products and quotients of each format, exact or halfway, down into the subnormals.
- fma: 400,000 triples of each format against the FMA instruction where the CPU has one; 400,000 products whose error `fma(x, y, -x*y)` equals Dekker's exact error computed without fma.
- binary32 square root: every 997th binary32 value (4.3 million), the integer root and the public function against `sqrtss`.
- Comparison: 300,000 pairs of each format against the compiler's `==`, `<`, `<=` and unordered; -0 equals +0, a NaN equals nothing.
- Conversions: 300,000 values each way between the formats (near binary32's range too: its subnormals and overflow) and from and to `i32`, `u32`, `i64`, `u64` against the compiler's, with the ranges exact; a NaN narrowed keeps the top of its payload; -0.5 is 0 for the unsigned types and -1 is refused.
- binary32 of RFC-0054's functions: 300,000 values, each of `floor` `ceil` `trunc` `round` `rint` `fmod` `fmin` `fmax` `frexp` `ldexp` as binary64's on the widened value narrowed by the compiler; classification, sign and bits.

### `tests/test_unit_float_math` - float_math: math.h's transcendental functions correctly rounded

RFC-0056's and RFC-0058's `float_math.h` (35 functions), binary64 and binary32, on both paths: the public functions (the CORE-MATH FPU path where this build and processor take it) and the integer path (`proven_float_math_int_`). No libm, no MPFR: the expected results are carried in `tests/test_unit_float_math_vectors.h`, computed with GNU MPFR.

- Which path: on x86-64 with FMA and AVX2, and neither `PROVEN_FLOAT_SOFT` nor `PROVEN_FLOAT_MATH_SMALL`, the FPU path.
- Special values: 227 rows of binary64 as bits on both paths - `exp` of the zeros, the infinities, a signalling NaN, past the overflow and under half the smallest subnormal; `log` of 1, the zeros, -1, the infinities and the smallest subnormal; `sin`, `cos`, `tan` of the zeros, the infinities and the smallest subnormal; `atan2`'s signed zeros and infinities (+-pi, +-pi/2, pi/4, 3pi/4, -0) and NaNs; `pow`'s Annex F cases (a quiet NaN to the power 0 is 1, a signalling one is the NaN quieted, -1 to the infinities, the zeros to odd and even powers, the infinities, a negative base to a non-integer) and exact results (9^0.5 = 3, 40^3, 2^-1074, 2^-1075 to +0, 3^40 rounded once); for RFC-0058's functions the zeros, infinities and NaNs of each, `exp2` and `exp10` of integers (2^-1075 and 10^23 ties to even, 10^22 exact), `log2` and `log10` of exact powers, `cbrt(-27)`, `hypot(3, 4)`, `hypot` of an infinity and a quiet NaN, `hypot` past the largest double, `asin`, `acos`, `atanh` at +-1 and beyond, `acosh(1)` and below, `erf` past 8 (1) and of the smallest subnormal, `erfc` of -8 (2), of 8, of 27 (a subnormal) and of 27.25 (+0), `tgamma` and `lgamma` at their poles, `tgamma(172)` = +inf, `lgamma(1)` and `lgamma(2)` = +0, the signs of `sinpi`, `cospi` and `tanpi` at the integers, half-integers and quarter points, `rsqrt(-0)` = -inf, `pown` and `compoundn` at `n = 0` (NaNs too), at -1, at INT64_MIN, `rootn` of perfect powers; binary32's forms of twenty-four of them, `erfc(10)` the smallest subnormal and `erfc(10.0625)` +0 among them.
- MPFR's results: about 5,700 inputs - every 60th of CORE-MATH's lists of hard-to-round cases for the first seven functions (binary64, binary32 `atan2` and `pow`), about 40 of each list for the other twenty-five that have one (binary64, binary32 `hypot`), and 40 random inputs per function and format; every positive integer for `tgamma` (to 172, binary32 36), and the floats next to `lgamma`'s zeros; `atan2` where `y/x` is below 2^-100 and on a midpoint, on a value or next to one - through the public functions and through the integer path.
- The two paths agree: 300 random inputs of each function and format near 1, the same bits.
- `lgamma_sign`: 36 named values of both formats (the intervals between poles, the poles, the last non-integers, infinities, NaNs) and 4,000 against `tgamma`'s sign bit; the value is `lgamma`'s.
- Hardware exception flags and `errno`: `log(0.0)`, `log(-1.0)`, `sin(1.5)`, `exp(1000.0)` and `log(1.0)` return exact bits and preserve `errno` (both `0` and pre-set `42`) and MXCSR rounding mode on both paths; on x86-64 the integer path leaves MXCSR exception flags untouched (cleared or pre-set `UE`), while the FPU path matches the documented hardware flags (`ZE`, `IE`, `PE`, `OE|PE`, `0`) when cleared and preserves pre-set `UE`.

### `tests/test_unit_small_tables` - the size switches change no result

The test compiles its own copy of `float/src/decimal_input.c` with `PROVEN_FLOAT_DECIMAL_SMALL=1` and of `src/proven/hash.c` with `PROVEN_CRC32_SMALL=1`, under other names (`tests/test_unit_small_tables_copy.h`), and compares it with the library in the same program.

- Shortest digits: every power of two of both formats and its neighbours, every subnormal power of two, sixteen values whose shortest form is exactly on a rounding boundary, 20,000 random values of each format: the same digits and exponent.
- Parsing: the edges of overflow and underflow, ties, 4,000 integers on or next to a tie, 20,000 random decimals of up to 45 digits, 10,000 shortest forms read back: the same bits and the same error. The copy's counters show it took the exact path.
- CRC-32 and CRC-64: one table against the sliced tables, every length to 600 and offset to 7, and the published check values.

Failure tip: a difference in digits or bits is in `proven_float_shortest_digits_core` or `proven_float_convert_decimal_impl`; in a CRC, in `crc32_soft` or `crc64_soft`.

### `tests/test_unit_float_rfc_0001_cases` - RFC-0001 parse audit

Intent: verify the decimal-to-binary64 rewrite still satisfies the explicit named cases from RFC-0001.

Failure tip: inspect RFC-0001, float/include/proven/float_parse.h, float/src/float_parse.c, and float/src/decimal_input.c if a named RFC audit case fails.

### `tests/test_unit_float_shortest_known` - float shortest known values

Intent: verify the shortest float formatting policy emits the documented exact spellings for representative f64 and f32 values.

Failure tip: inspect float/src/float_format.c if the shortest-policy output drifts or if RYU requests stop reaching the active backend.

### `tests/test_unit_float_shortest_roundtrip` - float shortest round-trip

Intent: verify shortest float formatting round-trips through host strtod for representative f64 and f32 values.

Failure tip: inspect float/src/float_format.c if the shortest output stops round-tripping, and keep the host strtod oracle limited to tests.

### `tests/test_unit_float_shortest_scientific_guard` - float shortest scientific guard

Intent: verify the shortest float formatter handles very small finite values by producing a valid shortest candidate instead of an invalid scientific normalization result.

Failure tip: inspect float/src/decimal_input.c and float/src/float_format.c if the shortest formatter rejects a tiny finite value or emits an invalid scientific spelling.

### `tests/test_unit_float_shortest_tie_break` - float shortest tie-break corpus

Intent: verify the shortest corpus keeps the 0.001 fixed-versus-scientific tie-break cases pinned for both widths.

Failure tip: inspect tests/test_unit_float_shortest_roundtrip.c and tests/test_differential_float_corpus_f64.c if the tie-break corpus disappears or is renamed.

### `tests/test_unit_mem_copy` - bounded memory copy

Intent: verify proven_mem_copy copies within capacity, rejects overflow without writing, treats a zero-size source as a no-op, and rejects null pointers.

Failure tip: inspect proven_mem_copy in src/proven/memory.c if a copy overflows, writes on rejection, or mishandles empty/null inputs.

### `tests/test_unit_scan_f64_bounds` - float scanner boundary behavior

Intent: verify float scanning treats underflow as signed zero, reports overflow deterministically, and preserves cursor rollback at the true boundary cases.

Failure tip: inspect proven_scan_f64 exponent-to-value handling and final finite checks if a boundary token returns the wrong error or wrong sign.

### `tests/test_unit_sysio_scanner_boundary` - sysio scanner boundary refill

Intent: verify buffered sysio scanning resumes across a chunk boundary, refills as needed, and only reports EOF after the final token is consumed.

Failure tip: inspect proven_sysio_scanner_scan_v2_impl staging, refill handling, and EOF transition behavior when a token reaches the end of the buffer.

### `tests/test_unit_u128_mul` - wide multiply helper

Intent: verify the shared 64x64 to 128-bit multiply helper returns exact high and low halves for representative operands.

Failure tip: inspect float/src/decimal_input.c if the wide multiply helper stops matching the reference product.

### `tests/test_unit_u8str_borrow` - U8 string borrow (fixed-capacity over caller memory)

Intent: verify proven_u8str_borrow/_reset: fixed-capacity ops and fmt work, growing ops refuse to reallocate caller memory, and destroy is a no-op. Check exact fits, untouched spare storage, zero capacity, embedded zeros and explicit C conversion.

Failure tip: inspect proven_u8str_borrow/_reset and the borrowed-flag guards in reserve/append_grow/replace_at_grow/destroy.

### `tests/test_unit_public_surface_gaps` - the public functions nothing had ever called

Intent: exercise the shipped, documented public API that no test touched - `proven_fs_symlink` (creation, resolution, stat-follows, refusal to clobber), the bounds-checked mem slices (including `offset+size` overflow), the formatter's caller-supplied-scratch path, the mutable map/array lookups (a write through `get_mut` must be visible), `linear_search` on an UNSORTED array, `proven_u16str_create_from_view` (exact unit capacity), and the standard-stream bridges that shipped with only their siblings covered.

Failure tip: the gap list was found by diffing every `proven_*` symbol in `include/proven` against every one named in `tests/` or `manual/examples/`. Untested public API is where bugs live, because nothing has ever disagreed with it.

## Contract and hardening tests

The public invariants: misuse, corrupted structs, exhausted allocators, refused input. These say what the library *refuses to do*, which is the half a caller cannot infer from the happy path.

### `tests/test_contract_allocator_dealloc` - allocator deallocation policies

Intent: document and verify the different deallocation policies exposed through the allocator trait.

Sub-checks:

- Allocates from an arena through the generic allocator trait.
- Calls the arena free function and verifies it is intentionally a no-op.
- Resets the arena as the correct lifetime-ending operation.
- Allocates from the heap allocator and frees through the heap trait.

Failure tip: inspect `src/proven/arena.c`, `src/proven/heap.c`, and the allocator trait definition. Do not make arena `free` reclaim individual blocks; that would break the arena lifetime model.

### `tests/test_contract_arena_panic` - arena panic path

Intent: verify panic-on-allocation-failure behavior is deterministic and does not fire on successful arena allocation.

Sub-checks:

- Installs a test panic handler with `proven_set_panic_handler`.
- Allocates successfully with `alloc_or_panic` and confirms no panic occurred.
- Requests more memory than the arena can provide.
- Confirms the panic hook was invoked exactly for the out-of-memory path.

Failure tip: inspect `src/proven/arena.c` and `src/proven/panic.c`. Restore the panic hook carefully in tests so later tests are not affected.

### `tests/test_contract_fmt_failure_policy` - formatter failure policy

Intent: verify formatting append policies are explicit: fixed-capacity atomic, fixed-capacity truncating, and allocator-backed growable.

Sub-checks:

- Appends formatted output with growable allocation.
- Populates a small fixed string.
- Confirms fixed-capacity formatting reports out-of-bounds and leaves the string unchanged.
- Confirms truncating formatting writes the partial count and reports required size.
- Confirms content after truncation matches the expected prefix.
- Checks extremely large padding specs for safe overflow handling.

Failure tip: inspect `fmt/src/fmt.c`. Track `written`, `required`, and destination length separately. Atomic failure must not modify the destination.

### `tests/test_contract_fmt_atomic` - the fixed-capacity format is atomic on failure

Intent: verify a failed fixed-capacity format leaves the string byte-for-byte as it was - after an overflow, after a format error discovered halfway through the output, and after an argument-count error - and that it still reports how many bytes it needed.

Failure tip: inspect the single-pass branch of `proven_u8str_fmt_v2_internal` in `fmt/src/fmt_grow.c`. It writes as it goes, so atomicity rests on the rollback restoring `internal.len`.

### `tests/test_contract_map_hardening` - map borrowed-key hardening

Intent: verify borrowed U8 keys that point into internal map storage are rejected when debug validation or `PROVEN_HARDENED` is enabled.

Sub-checks:

- Inserts a normal external borrowed key and confirms it still works.
- Constructs a borrowed view that points into the map's own internal storage.
- Expects `PROVEN_ERR_INVALID_ARG` for that internal-storage key when the validation gate is active.

Failure tip: inspect the borrowed-key range guard in `src/proven/map.c` if an internal pointer is accepted or if ordinary borrowed keys stop working.

### `tests/test_contract_pool_misuse` - pool double-free hardening

Intent: verify the pool free trait catches repeated frees when debug validation or `PROVEN_HARDENED` is enabled.

Sub-checks:

- Installs a test panic handler.
- Allocates one fixed-size block through the pool allocator trait.
- Frees the block once successfully.
- Frees the same block again and expects the validation path to reach the panic handler when hardening or debug validation is active.

Failure tip: inspect `src/proven/pool.c`. The repeated-free check must remain gated on debug validation or `PROVEN_HARDENED`, and the test should only require the panic path when that gate is active.

### `tests/test_contract_scan_f64_overflow` - float scanner overflow

Intent: verify a very large floating-point token reports `PROVEN_ERR_OVERFLOW` instead of silently accepting infinity.

Sub-checks:

- Builds an input with roughly 1000 decimal digits.
- Scans it as `f64`.
- Confirms the error is `PROVEN_ERR_OVERFLOW`.

Failure tip: inspect `proven_scan_f64` in `fmt/src/scan_float.c` and math helper behavior in the PAL. Do not accept `inf` as a successful parsed finite value.

### `tests/test_contract_sysio_scan_nonseekable` - non-seekable sysio rejection

Intent: verify one-chunk file scanning rejects pipe/stdin-like inputs before consuming data.

Sub-checks:

- Checks the helper returns `PROVEN_ERR_UNSUPPORTED` for a non-seekable handle.
- Checks the scan destination is left unchanged on the early rejection path.
- Checks the original pipe payload is still readable after the rejected scan attempt.

Failure tip: inspect `io/src/io_scan.c` and make sure the one-chunk scan path probes seekability before reading.

### `tests/test_contract_sysio_scan_truncation` - chunked sysio scan truncation

Intent: verify one-chunk file scanning rejects inputs that exceed the fixed buffer, refuses borrowed string outputs that would escape its local buffer, and leaves the stream reusable after a failed attempt.

Sub-checks:

- Checks a chunk-full literal reports the bounds error used by the one-chunk scan path.
- Checks the file cursor is still usable after the failure.
- Checks the trailing integer is not consumed by the failed scan.
- Checks a string-view destination is refused before reading, stays unchanged, and leaves the input available to a subsequent scalar scan.

Failure tip: inspect `io/src/io_scan.c` and `tests/test_contract_sysio_scan_truncation.c`.

### `tests/test_contract_float_module_layout` - float module scaffold

Intent: verify the shared float helpers live in a dedicated internal translation unit instead of being copied into fmt.c and scan.c.

Failure tip: inspect float/src/decimal_input.c, float/src/float_decimal.h, fmt.c, scan.c, and nob.c if the shared decimal helper scaffold regresses.

### `tests/test_contract_public_structs` - public array/map/filesystem contracts

Intent: verify corrupted public array and map structs fail safely and filesystem append-mode requests keep write intent explicit.

Failure tip: inspect public invariant guards in array/map mutation entry points and the filesystem open-flag translation if a corrupt struct or append request slips through.

## Regression tests

One test per defect that actually shipped. Each is named for what broke, not for a version or a number, and each was verified to FAIL against the pre-fix source. A regression test that passes before the fix is not a regression test.

### `tests/test_regression_net_connect_pending` - a connect under way

Over loopback. Windows takes two seconds to refuse a port nobody listens on, and the test is about that time; elsewhere it is refused at once.

Sub-checks:

- A refused connect: not finished while it is under way, and a selector is told of its end, whether finish was asked early or not.
- A connect that is made: connected by asking alone, carries a byte, and finish says so again; the blocking call, refused and made.

Failure tip: inspect `proven_sys_net_connect_result` and `proven_sys_net_evt_arm` in `net/platform/proven_sys_net.c`.

### `tests/test_regression_http3_port` - port 0 for TCP and UDP

Linux, with HTTP/3 (elsewhere it passes at once): the test supplies `bind`, which hands out numbers in order and denies UDP 200 of those it gives TCP, as Windows does.

Sub-checks:

- A server and a port for several loops find a number free for both, with UDP's own numbers beginning outside TCP's denied run and in it.
- A named port is not changed; without HTTP/3 the first number is taken.

Failure tip: inspect `ev_port_try` and its two callers in `net/src/http_event.c`.

### `tests/test_regression_rng_unseeded` - an unseeded or failed generator is inert

Intent: verify a ChaCha generator that was never usable never hands back bytes that *look* usable. Three defects, found by the standing audit, all with that shape.

Sub-checks:

- `proven_chacha_rng_next(NULL)` is 0. It used to declare an 8-byte scratch, call `_fill` (which returns immediately for a NULL generator, touching nothing), and read the scratch anyway - returning the caller's own stack as randomness. It was the only entry point in the module without a NULL guard.
- A never-seeded, stack-declared generator yields zeros and an **invalid trait**. `used == 0` is exactly what a zero-initialised struct holds, and the fill path read that as "a full block of fresh keystream is ready" - and copied its own uninitialised `block[]` out. A silent stack disclosure.
- A generator whose seeding FAILED stays inert **past the first block**. Zeroing the state was not enough: ChaCha over an all-zero state emits an all-zero *first* block, so "the caller gets zeros" was true for exactly 64 bytes - and then the counter advanced and block 1 was a normal-looking, fixed, publicly derivable keystream.
- The control: a properly seeded generator is valid, produces a real keystream, and is still ChaCha20 byte for byte. The guard changed nothing about the maths.

Failure tip: inspect the `seeded` marker in `proven_chacha_rng_t`. `used` alone cannot encode usability, because a zero-initialised struct is the shape of "never seeded".

### `tests/test_regression_read_line_exact_fit` - a line that fits the buffer is a line, not an error

Intent: verify the reader enforces the rule it documents. It said "a line **longer** than the buffer is `PROVEN_ERR_OUT_OF_BOUNDS`" and enforced something stricter - it refused any line that *filled* the buffer.

It had to, because it asked the wrong question first: it answered "too long" before attempting a fill, since a fill cannot tell "buffer full" from "source ended". But a full buffer means one of three things and only one is an error - the next byte is the newline that ends the line; the source has ended and what is held IS the final line; or the line really is too long. One byte of lookahead tells them apart.

Sub-checks:

- **The data-loss case:** a 4-byte file with no trailing newline, read through a 4-byte buffer, returns its 4 bytes. It used to return `OUT_OF_BOUNDS`, with the entire contents of the file unreachable through this API.
- A line exactly the size of the buffer, terminated by the next byte, is returned - and the stream carries on.
- A CRLF split at the boundary yields the line without its `\r`.
- A line *genuinely* longer than the buffer is still `OUT_OF_BOUNDS`, never a truncated line returned as a success - that is the corruption the check existed to prevent, and the fix must not trade one for the other.
- The ordinary cases keep working at every buffer size that fits them.

Failure tip: inspect the buffer-full branch of `proven_reader_read_line` in `io/src/stream_input.c`, and the `peek` / `has_peek` lookahead on `proven_reader_buffered_t`. The looked-at byte belongs to the stream: it is stashed, not dropped.

### `tests/test_regression_read_line_peek_eof` - a stream byte stranded after a too-long line is not lost

Intent: verify that after `proven_reader_read_line` reports `OUT_OF_BOUNDS` (stashing one lookahead byte), a following raw `proven_reader_read` reaches that byte instead of returning a spurious EOF - so a read-to-EOF loop does not silently lose the byte peeked past the over-long line.

Failure tip: inspect `reader_buffered_fill` in `io/src/stream_input.c`. It must report whether it made the buffer non-empty (a re-inserted peek byte is progress), not just whether the source handed over new bytes this call. `return r.value > 0` alone stranded the peek at EOF.

### `tests/test_regression_split_empty_sep` - an empty separator ends the split

Intent: pin RFC-0005 section 1.1: a split on an empty or null separator yields exactly one field, the whole input.

Sub-checks:

- For sources `"abc"`, `""` and `",,"`, and for an empty and a null separator, the iterator yields one field. Fields are counted up to a cap, so the hang is reported, not reproduced.

Failure tip: step 2 of `proven_u8str_view_split_next` (the empty-separator case, before any search) is missing or has moved after the search. With it removed, this test fails in bounded time.

### `tests/test_regression_float_exact_pow5` - the exact float fallback uses an exact power of five

Intent: verify an exact halfway value in the `56..350` exponent window breaks to even, and that values just below and just above a rounding boundary there land on the correct double.

Note: the exact big-integer tier is the one that makes "correctly rounded, ties-to-even, bit-identical to a correct `strtod`" true. It built `5^q` above the exact table by shifting a **rounded** Eisel-Lemire table entry, and `5^q` is odd, so the shift was never exact. A differential run against glibc found 2,923 misrounded values - all of them exact ties. The expectations here were verified with exact rational arithmetic, not against a host `strtod`, so the test states what is true rather than what this machine agrees with.

Failure tip: inspect `proven_float_bigint_build_pow5_cached` in `float/src/decimal_input.c`.

### `tests/test_regression_job_permit_starvation` - job permit starvation deadlock

Intent: verify a permit spent on an empty queue cannot strand the jobs behind it.

A permit on the workers' semaphore used to mean "take exactly one job". That is sound only if a woken worker can always find the job its permit announced, and it cannot: the queue hands out slots in order, so a producer that has claimed slot *n* and not yet published it hides slot *n+1* from every consumer. The worker woken for *n+1* reads an empty queue, spends the permit, and parks - and when *n* is published a moment later there is no permit left to announce the work. Lose enough of those and the queue stops draining; because it never empties, no worker reaches its exit test either, so `close` and `destroy` wait on threads that never finish.

Sub-checks:

- Six rounds of 24 producers - far more than the machine has cores - against a **four-slot** queue, so the window between claiming a slot and publishing it is hit constantly.
- Each round closes and destroys the system, which is where the hang appeared.
- Every accepted job must have run by the time `destroy` returns.
- A watchdog thread turns a deadlock into a reported failure naming the round. Without it the failure has no assertion to fail - the process simply stops, and the whole suite stops with it.

Note: verified to FAIL against the pre-fix source - five deadlocks in five runs, where the stress harness needed heavy background load to hang in 18 runs out of 40. The fix is that a permit now means "there may be work" and a woken worker drains the queue rather than taking one job from it.

Failure tip: a worker is parked while the queue still holds work. Check that the worker loop drains rather than taking a single job per permit.

### `tests/test_regression_float_parse_concurrency` - concurrent float parsing

Intent: verify the public decimal parser has no shared writable state across concurrent Clinger, Eisel-Lemire, subnormal, and exact-fallback conversions.

Sub-checks:

- Runs eight PAL threads through four fixed-bit decimal cases for 2,000 iterations each.
- Keeps all writable result state in a separate context for each thread.
- Checks the consumed length and exact binary64 bits on every conversion.
- Gives TSAN a focused regression for the process-global path counters that previously raced.

Failure tip: run this test under TSAN and inspect `float/src/decimal_input.c` for global path counters or shared scratch storage.

### `tests/test_regression_scanner_float_split` - a float split across the scanner buffer

Intent: verify a float whose exponent, sign, or mantissa lands on the buffered scanner's refill boundary still scans to its exact value (not a mantissa-only truncation, not a dropped sign that desyncs the stream), across every buffer size, and that genuine garbage is still an error rather than an endless refill.

Failure tip: inspect `proven_scan_f64` in `fmt/src/scan_float.c`. It must flag `needs_more` both when a valid float might still grow and when a FAILED parse left only a float prefix. Found by a fmt -> file -> scanner -> float round-trip.

### `tests/test_regression_scanner_short_read` - the scanner over a pipe

Intent: verify a token split across two pipe writes scans whole, that the rest of the stream stays readable, and that a failed read is `PROVEN_ERR_IO` rather than a clean end of input.

Also: a hexadecimal `0x` that arrives before its digits, and hex digits split across two writes, scan whole through `{:x}` (a planted removal of the `0x` stream signal was caught).

Note: runs on both platforms - an anonymous pipe (`pipe()` or `CreatePipe`) fed by a writer thread. `read()` on a pipe returns whatever has arrived; treating that as EOF truncated the token *and* discarded the rest of the stream. Regular files hide the bug entirely, which is why the whole suite passed.

Failure tip: inspect `scanner_fill` in `io/src/io_scan.c`.

### `tests/test_regression_map_churn` - a map with churn does not grow without bound

Intent: verify a bounded live set with endless insert/remove keeps the capacity bounded, that live keys survive an in-place rehash, that removed keys stay removed, and that a genuinely growing map still grows.

Note: `used` counts tombstones and never falls on its own, so an unconditional doubling grew a steady-state cache forever - 100 live entries reached 33 MB. Not a leak, which is why nothing caught it.

Failure tip: inspect `map_rehash` in `src/proven/map.c`.

### `tests/test_contract_sort_alignment` - the sort never hands the comparator a misaligned element

Intent: verify sorting over-aligned elements passes only correctly-aligned pointers to the caller's comparator, and still sorts.

Note: the check lives in the comparator, so it fails in **every** build mode, not only under UBSan. A contract only one build enforces is a contract that breaks in release.

Failure tip: inspect `insertion_sort` in `src/proven/algorithm.c`.

### `tests/test_unit_fs_temp` - temporary files

RFC-0062's part of `fs.h`.

Sub-checks:

- A directory in the usual place, and a file in it: the name, owner-only modes (POSIX), written and read; discarded, kept, kept and discarded, renamed and forgotten, removed by somebody else.
- Two thousand names: no two alike.
- Refusals: prefixes with a separator, a NUL, a staging name's end or too long, and on Windows what is no name there; a directory that is not there; each allocation failing in turn; nothing made and no memory kept.

Failure tip: inspect the last section of `fs/src/fs.c`.

### `tests/test_unit_fs_dirh` - names under a directory handle

RFC-0070 P1. Every check runs under a temporary root that the test makes and removes; the links point out of it, at a file the test then reads back unchanged.

Sub-checks:

- The root: opened, a file in place of a directory refused, closed twice-safe (a zeroed handle).
- The name rule: empty, `.`, `..`, a separator, a NUL, invalid UTF-8, 1,024 bytes; on Windows also `\`, `:`, the reserved characters, a control character, a trailing dot or space, and the device names with and without an extension. Nothing is made.
- Files and directories: made, opened, written and read, removed by kind, the other kind refused, a full directory refused; a listing's `dev` and `ino` equal `proven_fs_stat_at`'s, and two listings of one handle each start at the beginning.
- Links not followed: a link to a file, to a directory and a dangling one (on Windows also a junction, when the system lets the test make one) - opened in every mode, made over, opened as a directory: `IS_LINK`, and the target untouched; stat reports it; removed and renamed as itself.
- Rename across two handles: moved, a taken name `EXISTS` without `replace`, replaced with it, a read-only file not replaced.
- Times: set in seconds and nanoseconds and read back as the file system keeps them, one kept with `PROVEN_FS_TIME_KEEP`, an out-of-range nanosecond count refused; the link count of a hard-linked file; `proven_fs_final_name` ends with the name as stored.
- The swap race: 4,000 rounds of another thread swapping a directory and a link at one name while this one opens under it; no open ever reaches the target.

Failure tip: inspect the last section of `fs/src/fs.c` (the name rule and the error mapping) and of `fs/platform/proven_sys_fs.c` (the calls per platform).

### `tests/test_unit_fs_owner_only` - owner-only files

RFC-0070 P2. Every check runs under a temporary directory that the test makes and removes. Others are given access the way a careless tool would: on POSIX a group read bit, on Windows `icacls ... /grant *S-1-1-0:R` (Everyone, by SID); where that is refused the sections that need it print a NOTE and do not run.

Sub-checks:

- The mode word: `PROVEN_FS_OWNER_ONLY` without `CREATE` or `CREATE_NEW` refused by `proven_fs_open` and `proven_fs_open_at`; the check on a missing path and with no `out`.
- Made owner-only: a file by path and under a handle, a directory by path and under a handle, each checked through the open file and the path; on POSIX no group or other bit, on Windows the owner the user and a protected DACL of exactly the user and SYSTEM, read back; an append-only handle (Windows: no right to read the security on it) checked by both routes.
- An existing, widened file opened with the flag (by path, and truncated under a handle) is left as it was.
- Narrowed: a widened file made owner-only (POSIX 0640 to 0600; Windows the DACL read back); a directory narrowed while the widened file inside keeps its permissions until narrowed itself; a missing path.
- Windows: a file made by a plain create inside an owner-only directory inherits the two entries only. POSIX: a link at the name refused by the owner-only create and mkdir under a handle, and followed by the path check.

Failure tip: inspect the owner-only section at the end of `fs/src/fs.c` and `proven_sys_fs_*owner_only*` in `fs/platform/proven_sys_fs.c` (on Windows `pv_owner_only_sd` and `pv_judge` in `proven_sys_fs_win.c`).

### `tests/test_unit_fs_unnamed` - a file with no name, a file's time, processor time

RFC-0064. On Linux the test supplies `open`, so that a file system without `O_TMPFILE` and names that are taken can be had.

Sub-checks:

- The file: written and read back; no name and no link and owner-only (POSIX), nobody else can open it (Windows); not inherited; gone after the close; the same where `O_TMPFILE` is refused; sixteen taken names; each refusal, and each allocation refused in turn.
- A program killed with one open leaves nothing.
- `modified_ns`: given times, before 1970 too, read back whole.
- Processor time: grows with work, past a second, never goes back, and stands still in a sleep.

Failure tip: inspect `proven_fs_temp_unnamed`, `proven_sys_fs_open_nameless` and `_vanishing`, `proven_sys_fs_stat_checked`, `proven_sys_time_process_ns`.

### `tests/test_unit_fs_walk` - the recursive walk

Intent: verify `proven_fs_walk` reports every entry once in pre-order with the right depth, reports a symlinked directory without descending into it, REPORTS an unreadable directory as an error rather than skipping it, honours `max_depth` while still reporting the boundary directory, and streams a wide directory rather than buffering it.

Note: this test was written **from the contract, before the implementation existed** - under the test-first rule in [Change policy](#change-policy) - and it landed red, in its own commit. It earned its keep immediately: it found the first draft of the contract ("follow symlinked directories, but stop at a cycle") quietly walking all of `/tmp`, and it found the implementation writing a NUL into the middle of a path view the caller was still holding. Neither would have been asked about by a test written afterwards to confirm code that already looked right.

Failure tip: inspect `proven_fs_walk_open/_next/_close` in `fs/src/fs.c`.

### `tests/test_unit_path` - cross-platform path and namespace algebra

Intent: verify freestanding path classification (POSIX, Windows drive/rooted/UNC/device/`\\?\` extended/ADS), lexical `dirname`/`basename`/`stem`/`ext`/`same_lexical`, `normalize` (collapse, reject escape, verbatim `\\?\`), `join` (refusing non-relative rhs, and a result that is no path), `relative`, `name_ok` (DOS devices, trailing dots/spaces), `safe_name`, and `win_to_extended`.

Failure tip: inspect `fs/src/path.c` and `fs/include/proven/path.h`.

### `tests/test_unit_fs_attrs` - file handle permissions, attributes, readlink, statfs, owner_only_at, NO_SPACE

Intent: verify `PROVEN_ERR_NO_SPACE`, `proven_fs_fchmod`, `proven_fs_chmod_at` (refusing symlinks with `PROVEN_ERR_IS_LINK`), `proven_fs_readlink_at`/`readlink`, `proven_fs_stat.attrs`/`attrs_supported`, `proven_fs_set_attrs`/`set_attrs_at`, `proven_fs_statfs_dirh`/`statfs_file`/`statfs`, and `proven_fs_make_owner_only_at`/`is_owner_only_at`.

Failure tip: inspect `fs/src/fs.c` and `fs/platform/proven_sys_fs.c`.

### `tests/test_unit_fs_scope` - path aliasing, canonical identity, scoped access, and multi-root sandbox

Intent: verify `obj_id` (128-bit Windows / POSIX `dev+ino`), `same_object`, `canonical`, capability denial, dotdot escape, ADS/DOS/trailing-dot rules, hardlink isolation (without truncating target), symlink confinement, owner-only guards, and multi-root sandbox allow/deny alias blocking.

Failure tip: inspect `fs/src/fs_scope.c` and `fs/include/proven/fs_scope.h`.

### `tests/test_unit_fs_listing` - bulk enumeration, OS discovery, scoped tree walking, and usage measurement

Intent: verify `proven_fs_roots`, `proven_fs_known_dir`, `proven_fs_is_remote`, `proven_fs_absolute`, single-pass slab/arena listings, index sort/filter, scoped tree walk (`skip_subtree`, symlink skip, cancel), hardlink-dedup usage measurement, and a name that is not text: the listing fails, or with `PROVEN_FS_DIR_OPT_SKIP_BAD_NAMES` leaves the entry out and counts it (skipped where the file system takes no such name).

Failure tip: inspect `fs/src/fs_walk.c` and `fs/include/proven/fs_walk.h`.

### `tests/test_unit_fs_ops` - safe file operations and operation receipts

Intent: verify `proven_fs_free_name`; the receipt log line (escaping of quotes, control bytes and bytes that are not UTF-8, a too-small buffer, `proven_fs_op_record_append_log`); `proven_fs_copy_file` (staged, mode and modification time kept, every clash policy, a read-only destination refused without `PROVEN_FS_OP_OVERWRITE_READONLY`, the same file and its hard link refused, a link at the destination never written through, a cancel from the progress callback leaving no file and no staging file, the last progress call reporting done equal to total; on Windows, through `CopyFileExW`, a second data stream copied with the file and a read-only source copied read-only with its time and no staging file left); `proven_fs_remove_tree` (links removed as links with their targets intact, read-only entries need `PROVEN_FS_OP_FORCE_READONLY`); `proven_fs_copy_tree` (link policies, a link the system refuses left out and counted under `PROVEN_FS_LINKS_COPY_OR_SKIP`, on Windows a junction made again as a junction and a directory link kept one; refusal into itself, clash at the top, merge, rollback of what it made); `proven_fs_copy_each` and `proven_fs_move_each` (files, directories and links mixed, each item's result and name, every clash policy, two items of one name, itself and below itself, progress and cancel, another volume); `proven_fs_move` (clash policies, a directory, a hard-link alias refused, across file systems through `/dev/shm` where it is one - a tree holding a FIFO refused with its source whole, and read-only entries, links and staging-named files all moved); `proven_fs_replace_keeping` (backup kept, a read-only stale backup, no target, no backup, a failed swap that keeps the older backup); a copy onto its own name under `PROVEN_FS_CLASH_RENAME_FREE` landing beside it; on Windows a junction removed as a link; and the scoped forms - receipts with scope-relative paths, escapes and links refused with their deny kind, missing capabilities, no link made, a hard-linked file inside a tree refused, a move and a copy between two scopes, replace_keeping, free_name and remove_tree in a scope. On Linux, in a child process whose kernel refuses chosen renames (a seccomp filter): the hard-link form of a no-replace rename (a file moved and one name left, a taken name `EXISTS`, a copy published, a directory `UNSUPPORTED`, the new name taken away again when the old one cannot go), and a swap whose last rename fails, its receipt naming where the old file is.

Failure tip: inspect `fs/src/fs_ops.c` and `fs/include/proven/fs_ops.h`. Link checks are skipped where the host refuses to create symbolic links, and the refused-link check where it makes them without the privilege (the junction check where `mklink /J` is refused); the rollback and failed-swap checks are skipped when the process can read a mode-0 file or write a 0555 directory.

### `tests/test_unit_fs_trash` - the OS trash, headless

Intent: verify the freedesktop.org home trash under a temporary `XDG_DATA_HOME` - the `.trashinfo` written first, `Path=` absolute and escaped as in URLs, `DeletionDate=` in local time, a second item of one name kept apart, `proven_fs_trash_many`, `proven_fs_trash_each` (going on past a missing item, each item's result, the receipt), `proven_fs_scope_trash` (and its refusals without `DELETE` or outside the scope); the trash at a mount point through `/dev/shm` where it is another file system and holds no trash yet - `$topdir/.Trash-$uid` made owner-only with `Path=` relative to `$topdir`, a trashed directory's `directorysizes` line (its on-disk size and its `.trashinfo`'s time), a `.Trash-$uid` others may enter refused with the item kept, an administrator's sticky `.Trash` taking it in `$uid`, and a `.Trash` without the sticky bit or that is a link passed over for `.Trash-$uid`; and `PROVEN_ERR_UNSUPPORTED` with the item left in place with no usable home. On Windows the Recycle Bin of a fixed drive and none for a share - through `IFileOperation`, a file and a folder with a file recycled, a missing name `PROVEN_ERR_NOT_FOUND`, a file recycled from a thread already in a multithreaded apartment; `proven_fs_trash_each` in batched shell runs (a missing item, one inside an earlier folder - kept out of that folder's run - and a repeat `PROVEN_ERR_NOT_FOUND`, a file held open refused and kept with the next one recycled); a path past `MAX_PATH` (by its 8.3 form) and one whose 8.3 form is past it too (by the staging rename), a name ending in a dot and one ending in a space recycled; the scoped form on that deepest path `PROVEN_ERR_UNSUPPORTED` with the item kept; and an alternate data stream `PROVEN_ERR_UNSUPPORTED`. Not covered here: the refusal of a delete for good (it needs the Recycle Bin turned off or too small, a system setting the test does not change; checked by hand, see the Windows run notes), and a failed rename back after a staged recycle.

Failure tip: inspect `fs/src/fs_trash.c` and `proven_sys_fs_trash_path` / `proven_sys_fs_trash_paths`. The POSIX run never touches the real home trash; the mount-point checks create and remove `/dev/shm/.Trash` and `/dev/shm/.Trash-$uid` and are skipped when either is already there.

### `tests/test_unit_fs_watch` - directory change watching and loop integration

Intent: verify RFC-0070 P3 (D-117) - argument validation, `CREATED`/`MODIFIED`/`RENAMED`/`REMOVED`/`ATTRIBUTES` (Linux; Windows reports attribute changes as `MODIFIED`), root-relative `/` paths, subtree watching without following directory symlinks, directory rename prefix updates, forced `OVERFLOW` (Linux `max_watches` refusal and new-subdir `OVERFLOW`; Windows small-buffer burst), standalone `proven_fs_watch_wait`, OOM fault injection across every allocation point, and `proven_loop_fs_watch_attach`/`close` across available backends (epoll, `io_uring`, IOCP) including open-to-attach retention, double-attach `PROVEN_ERR_BUSY`, close from inside `ready`, and loop destroy drain.

Failure tip: inspect `fs/src/fs_watch.c`, `fs/platform/proven_sys_fs_watch.c`, `net/src/loop_fs_watch.c`, and `net/src/loop.c`.

### `tests/test_unit_fs_faults` - proven_fs under a refusing allocator

Intent: verify, for `proven_fs_copy_file`, `proven_fs_copy_tree`, `proven_fs_copy_each`, `proven_fs_move`, `proven_fs_move_each`, `proven_fs_replace_keeping`, `proven_fs_remove_tree`, `proven_fs_trash` (a file, and a directory - whose `directorysizes` line, a cache, the refusing allocator leaves unwritten and must leave no half-written file), `proven_fs_trash_each`, `proven_fs_listing_read`, `proven_fs_measure_usage`, `proven_fs_free_name` and `proven_fs_op_record_append_log`, with the allocator refusing from the n-th request on for every n until the call succeeds (RFC-0078 section 10): each refused run is `PROVEN_ERR_NOMEM` with nothing left allocated (`proven_alloc_check`) and the files as they were - no copy and no staging file, a tree copy rolled back whole, a move and a swap not done, a tree removal's top still there, no reserved `.trashinfo` left - and the run that succeeds does what the call promises.

Failure tip: inspect the operation named in the failing check in `fs/src/fs_ops.c`, `fs/src/fs_trash.c` or `fs/src/fs_walk.c`: an allocation failure ignored, a block freed twice, or a staged file left behind.

### `tests/test_unit_proc` - child processes

Intent: verify RFC-0080 phase 1 with the test's own executable as the child (`--child <mode>`). The pure rules on every system: the Windows command line by the C runtime's quoting (spaces, empty, quotes, backslashes before a quote and at the end, a quote in the program refused, the 32,766-unit limit), batch names (`.bat`/`.cmd` with case ignored, trailing dots and spaces), PATH entries (empty, `.`, relative and drive-relative skipped, quotes stripped), the environment merge (`Path` and `PATH` one name on Windows and two on POSIX, the hidden `=C:` entries kept, unset, clear, the last of two settings winning). Then: argv byte for byte (spaces, empty, quotes, backslashes, Hangul and an emoji, a tab); exit 7, and a signal told apart from an exit code (POSIX); 1 MB on stdout and stderr at once with no deadlock; caps keeping their bytes and dropping the rest; a 300 KB stdin round trip; stderr lines without `\n` or `\r\n`; `MERGE_OUT`; a read and a wait reaching their deadline; a second wait's same status; kill; a write to a gone child `PROVEN_ERR_EOF` with no `SIGPIPE`; close reaping (POSIX) and ending a running child; `NOT_FOUND`, `PERMISSION` (POSIX) and `INVALID_ARG` for bad input; `run`'s deadline and stop; `kill_tree` reaching a grandchild, and `UNSUPPORTED` without `NEW_GROUP`; a grandchild holding stdout after the child exits read about 2 s, then killed; env set and unset; cwd; a copy of the program in the current folder not found through the current folder, `.`, an empty or a relative PATH entry, but found on an absolute one; `./program` taken against cwd; on Windows a `.cmd` refused by its name, with a trailing dot, with a trailing space and through PATHEXT, and run through `cmd.exe /c` with `PROVEN_PROC_WIN_RAW_LINE`; no descriptor above 2 in the child although one without close-on-exec is open (glibc 2.34+), no inheritable event reaching it (Windows); and with `SIGCHLD` ignored, the lost status `PROVEN_ERR_INVALID_STATE` and no kill sent. On Linux, a child that may not be killed (`kill` replaced by one that refuses): `run` answers TIMEOUT after 2 s, `close` returns, and the child still runs.

Failure tip: inspect `proc/src/proc.c` (the rules, `run`) and `proc/platform/proven_sys_proc.c` (the system calls). A hang is the two pipes deadlocking or a wait without its deadline; the scratch folder is `test_unit_proc.d` in the run folder.

### `tests/test_unit_tdb` - transactional tables

Intent: verify RFC-0074 phase 1 (`tdb.h`). A reference model - arrays of plain rows searched one by one and copied whole before each transaction - gets the same random operations as the database, 1,500 transactions without and 1,500 with one allocation in four refused; a quarter of them are undone. After each transaction every cell, count and table is compared, searches with up to three conditions are compared in all their forms (find with `after_row`, `skip` and `limit`, sorted both ways, first, count), and the hash indexes, links, dead rows and heap counts are checked from inside. Every third time several transactions run before one decision, and their changes are hidden and shown again: the tables must be as before all of them, then as after, and from inside too. By hand: every refusal and its code, values borrowed from the table being changed, text found over the whole heap but never across two rows, 60 tables of a few hundred texts with more and more cells changed, each search in one sweep giving the rows, in the order, of the comparison row by row, `proven_tdb_replace_text` by its rules and on 4,000 unique columns of short texts (refused exactly when the end would hold two alike), compaction of rows and heaps, row numbers given by the caller and the last possible one. A fixed script then runs with its k-th allocation and all later ones refused, for every k: all or nothing, and nothing left allocated.

Failure tip: inspect `db/src/tdb_store.c` (rows, indexes, undo, compaction), `db/src/tdb_query.c` (conditions and searches) and `db/src/tdb.c` (transactions). The random sequence is fixed: lower the number of transactions to find the first that differs.

### `tests/test_unit_tdb_file` - the files of proven_db

Intent: verify RFC-0074 phase 2. The engine's file calls go to a disk of the test's own, which knows what was synced, for bytes and for names. When its power goes, each 512-byte piece written since then stayed, did not, or did in part, in any mix, and so did each name; a failed sync may drop its pages for good, as on Linux. 900 databases live 14 openings each on it with random transactions, checkpoints and changes of durability, allocations refused in some; the power, the process or one call fails at a random call, recoveries included. Each opening must find exactly the first k transactions: in `PROVEN_TDB_FULL` none missing that was answered, and at most one that was not. A fixed life is then stopped, and made to fail, at each of its calls in turn. Damage: the log cut at every length, one bit of every byte of both files turned, rubbish and other databases' frames after the log, files missing or exchanged, each field of the `.tdb` wrong under right checksums, 6,000 random changes under right checksums. On the system's files: opening twice in one process, from four threads at once and from another process, leftovers of a checkpoint, backups and restoring, the transaction limit, and a child process killed 24 times while it writes. What a server does to the same files is played twice: step by step on one thread (up to four transactions in one frame, their changes hidden and shown again before the sync), and by the real server on that disk, 1,200 times stopped or made to fail at a random call while 24 writes and reads wait; whatever a write or a read was told must be there at the next opening.

Failure tip: inspect `db/src/tdb_log.c` (frames, recovery, checkpoints), `db/src/tdb_snap.c` (the `.tdb`), `db/src/tdb.c` (opening) and `db/src/tdb_file.c` (the system's calls, the lock). The disk's random sequence is fixed: lower the number of lives to find the first that fails. The power cut is played, not real: what a machine's own disk does after a sync is outside this test.

### `tests/test_unit_tdb_text` - proven_db as text

Intent: verify RFC-0074 phase 3, `proven_tdb_export` and `proven_tdb_import`. The text of a small database - every kind, both infinities, the ends of `i64`, control characters, a deleted row, a dropped table - is compared byte for byte. 300 random databases go to text and back, every tenth also through files, its log and its `.tdb`, and must give the same text again. Merging into a database with rows: each mode, columns by name in another order or left out, numbers used, deleted, rising, falling or null, table numbers taken or free, the numbers given out, a byte order mark, blank lines and CR LF. Fifty single cells and twenty-five texts, right and wrong, each error with its code and line. A text cut at every length, and with each byte changed in forty ways: refused with the tables as they were, or taken, and then its own text goes there and back. Each allocation of an import refused in turn; an export whose writer gives up.

Failure tip: inspect `db/src/tdb_text.c`: `put_cell` for what is written, the cursor (`value`, `string`, `number`) for what is read, `add_row` for merging. A row or table number that differs after an import is `proven_tdb_internal_next` in `db/src/tdb_store.c`, or its record in `db/src/tdb_log.c`.

### `tests/test_unit_tdb_server` - one database for many threads

Intent: verify RFC-0074 phase 4 (`tdb_server.h`). Six threads hand in 600 transactions each, some waited for one at a time and some up to four at once, some undone, to a server with room for three and one with room for 200 whose database is in files and folds its log on the way. Row numbers rise in the order of the transactions, so the table itself shows that each thread's were kept in its order, whole, and none lost. Six threads that wait 0 to 18 microseconds and then take the request back, its data on their stacks: run or cancelled, never both. With transactions held at a gate: no room, a deadline, taking back before and after the beginning, tickets released early, stopping while requests and a caller for room are waiting, two threads that stop at once. Each call from the server's own thread and each call on the database from another is refused. With a file layer whose sync waits at a gate: a read of what is kept is answered during the sync with the old state, an ordinary read after it with the new; writes that wait go into one frame with one sync, a failed one among them leaves the others, and a failed sync is told to each of them; too many changes to hide, the longest transactions, cancelling, and the two kinds of requests in turn. Then six threads on the system's files: pairs of rows are never seen halved, missing after an answer, or gone again.

Failure tip: inspect `db/src/tdb_server.c`; a wrong state seen by a read during a sync is `proven_tdb_internal_swap` in `db/src/tdb_store.c`. A hang is a wake that did not come (`work`, `room`, a ticket's `done`) or a place not given back. Run it under `./nob tsan` first.

### `tests/test_regression_fs_walk_errors` - the walk's error branches and TOCTOU safety

Intent: verify a `readdir()` that fails mid-directory is reported with the last path component as the name and the directory's own depth (not its children's), and that a directory swapped for a symlink at the moment of descent is not followed out of the tree.

Failure tip: inspect the readdir-failure branch of `proven_fs_walk_next` and the fd-relative, `O_NOFOLLOW` descent (`proven_sys_fs_dir_open_at`). Both defects were found by the standing audit and are pinned here against the same fault injection.

### `tests/test_regression_fs_review_0090` - faults of fs/ found by the review of RFC-0090

Intent: verify that an open that only looks (scope stat, canonical, sandbox, copy) does not wait on a FIFO, that a sandbox deny rule holds for a path made after it, that a refused scoped open truncates nothing, that creation under the owner-only rule is 0600 from birth, that a copy without memory keeps its destination, that a long non-ASCII name is written atomically, that opened files are close-on-exec, that a scope that follows links finds names under a linked directory, and that a subtree watch covers more directories than descriptors.

Failure tip: each section names its finding. A run ended by SIGALRM hung in the call of its section; look in `fs/src/fs_scope.c`, `fs/src/fs.c`, `fs/src/fs_ops.c` and `fs/platform/proven_sys_fs_watch.c`; on Windows also `fs/platform/proven_sys_fs_win.c`.

### `tests/test_contract_protected_destination` - one rule, every door

Intent: verify that a destination whose owner-write bit is clear is refused by **every** public function that replaces a file, with the same error, leaving the file exactly as it was.

Sub-checks:

- Eight doors, one by one: `proven_fs_open` for WRITE, for WRITE|TRUNC and for APPEND; `proven_fs_write_file`, `_atomic` and `_durable`; `proven_fs_copy`'s destination; and `proven_fs_rename`'s destination. Each must answer `PROVEN_ERR_PERMISSION`, and after each the file must still hold its contents **and** its mode.
- Clearing the mark lets the write through. A refusal that cannot be recovered from is a wall, not a rule.
- `proven_fs_remove` is deliberately **not** covered - deleting a name is a directory operation and POSIX has never let the file's mode have a say in it - but it must still answer `PROVEN_OK` or `PROVEN_ERR_PERMISSION`, never a bare `PROVEN_ERR_IO`.
- A refusal names itself: a missing name is `PROVEN_ERR_NOT_FOUND`, a protected one is `PROVEN_ERR_PERMISSION`.

Note: the list of doors is the point. This test exists because the rule was true of some functions and not others, and no one could see that by reading. Measured before it was one rule, on one platform: `write_file` refused, `write_file_atomic` succeeded, and `copy` succeeded **and left a 0444 file as 0664**. `proven_fs_rename` was the worst of them - it is what the atomic write is built on, so a caller refused by one got the result from the other, and the rule was one line of caller code away from being void.

Skipped as root (file modes refuse root nothing) and on a filesystem that does not honour a `0444` chmod, each with its reason printed.

Failure tip: inspect `internal_refuse_if_protected` in `fs/src/fs.c` and its call sites. Adding a public function that replaces a file means adding a door here.

### `tests/test_regression_fs_backslash_parent` - a backslash in a POSIX filename is not a separator (RFC-0008 H-003)

Intent: verify a durable write syncs the directory the file is actually in, when the filename legally contains a backslash.

Sub-checks:

- A durable write to `<dir>/a\b` succeeds and holds the new contents. It used to return an I/O error - *after* the rename had already published them, so the caller was told the write failed while looking at a file that had been replaced. The parent of that file is `<dir>`; the old rule computed `<dir>/a`, which does not exist.
- The decoy: with `<dir>/a` created as a real directory, the write must still sync `<dir>` and never `<dir>/a`. This is the case a `PROVEN_OK` assertion cannot see at all - the old code returns success and has synced the wrong directory - so the test records which directories were opened and names the one that was synced.
- Ordinary paths are unchanged: a plain slash path syncs the directory before the last slash, and a bare filename syncs `.`.
- A 250-character basename made of `x` and `\` is written atomically. The staging file is `<path>.pvtmpNN` and the basename is trimmed so that name still fits in `NAME_MAX`; under the old rule the basename was measured from the last backslash, so a long name measured as a short one, no trim happened, and the filesystem was handed a name too long to create.

Note: POSIX-only; compiles to a skip on Windows, where a backslash *is* a separator and `proven_fs_sync_dir` is `PROVEN_ERR_UNSUPPORTED` anyway. The observation seam is a definition of `open()` in the test, bound to the platform layer's call by the linker, forwarding to the real `openat` syscall - `proven_fs_sync_dir` opens the directory read-only to fsync it, so the record says what was synced.

What it does not prove: the Windows path rules - drive roots, UNC shares, extended-length paths - have no result here. `proven_fs_is_absolute` is deliberately left accepting Windows spellings everywhere; it classifies a path that may have come from elsewhere rather than resolving one on this machine.

Failure tip: inspect `internal_is_separator` and `internal_parent_dir` in `fs/src/fs.c`.

### `tests/test_regression_job_seq_wrap` - queue sequence comparison at the sign boundary (RFC-0008 H-004)

Intent: verify the job queue decides what to do with a cell by **modular** distance in the unsigned counter type, and that it is unambiguous everywhere the counters can be.

Sub-checks:

- The classifier at the exact state the RFC reproduces: capacity two, an enqueue position at `PTRDIFF_MAX + 1`, a cell one lap behind it. The old code wrote that comparison as `(proven_ptrdiff_t)seq - (proven_ptrdiff_t)pos`, and those two positions cast to `PTRDIFF_MAX` and `PTRDIFF_MIN` - whose difference does not exist in the type, even though the distance being asked about is -1. UBSan reports it, and no concurrency is involved: a legitimately full queue at that boundary is enough.
- Distances of -1, 0 and +1 taken at nine positions, including 0, the sign boundary, and `SIZE_MAX`, so the wrap to zero and the wrap across the sign are both covered.
- The far edges: the largest AHEAD distance is one below half the counter range, and half the range itself already reads as BEHIND. An off-by-one in the sign-bit test shows up here and nowhere else.
- A queue capacity at half the counter range is `PROVEN_ERR_INVALID_ARG` **before** anything is allocated. Past that limit ahead and behind stop being distinguishable, so the limit is a correctness condition, not a resource one. The existing power-of-two and minimum-size guards still hold.
- A source check that neither queue path computes a signed difference again, and that both go through the one shared helper. Two copies of a comparison this easy to get wrong are two chances to get it wrong differently.
- An ordinary capacity-two queue with one worker still accepts work, runs every accepted job exactly once, and shuts down.

Note: the test reads the classifier from `src/proven/proven_internal_jobseq.h` rather than seeding a live queue. Seeding one means compiling a second copy of `job.c` into the test executable, and one implementation compiled twice is a thing that can disagree with itself. The RFC's Appendix B probe does exactly that on purpose, as a one-off reproduction under UBSan; it is not what a registered test should be built on.

Failure tip: inspect `src/proven/proven_internal_jobseq.h` and the two call sites in `src/proven/job.c`.

### `tests/test_regression_fs_private_staging` - staging files are created private (RFC-0008 H-002)

Intent: verify that replacing a 0600 file - atomically or durably - stages the new contents in a file that is *created* 0600, and that a new copy destination is created the same way.

Sub-checks:

- Rewrites a 0600 file with `proven_fs_write_file_atomic` and requires the `.pvtmpNN` staging file to have carried no group or other bits at the instant it was created. It used to be created with `0666 & ~umask` - 0644 under the usual umask - and narrowed a moment later. A `chmod` cannot revoke a descriptor another user opened in that moment, and the private payload is then written through the file that descriptor still points at.
- Repeats it through `proven_fs_write_file_durable`, which shares the implementation.
- Copies a 0600 source to a name that does not exist yet and requires the destination to be created private too, then to end up 0600.
- Pins the unchanged default: a brand-new atomic target is still `0666 & ~umask`. Restrictive creation is for carrying an existing target's mode across, not a new default-permissions policy.
- Repeats the first case under `umask 0000`, where the default creation mode is 0666. A staging file that is still private there proves the mode came from the creating call and not from the process umask, which is shared mutable state the library must not touch.

Note: POSIX-only; compiles to a skip on Windows, whose confidentiality story is ACLs and needs a native test. The observation seam is a definition of `open()` in the test itself, which the linker binds the platform layer's call to; it forwards to the real `openat` syscall and records the mode each created file was born with. That makes the check deterministic - unlike the watcher thread in `test_regression_fs_perms_and_types`, there is no race to win. The test works under the system temporary directory and skips itself, with a reason, on a filesystem whose inherited ACLs do not honour creation modes at all.

What it does not prove: nothing here addresses a hostile writer in the directory, readers who already held the old file open, ACL preservation, or secure erasure.

Failure tip: inspect `internal_write_file_atomic` and `proven_fs_copy` in `fs/src/fs.c`, and the private-create flag in `fs/platform/proven_sys_fs.c`.

### `tests/test_regression_fs_perms_and_types` - filesystem permissions and entry types

Intent: verify a copy carries the source's mode, that an atomic write never exposes its contents under a wider mode, that a symlink and a FIFO are `PROVEN_FS_TYPE_OTHER`, and that syncing a PRIVATE mapping is `PROVEN_ERR_UNSUPPORTED`.

Sub-checks:

- Copies a 0600 file and checks the destination is 0600. It used to be 0644: the destination was created with the process umask and the source's mode was never carried across.
- Runs a watcher thread that stats every temp file *that already holds bytes* during a 16 MiB atomic rewrite of a 0600 target. If any of them is group- or world-readable, the window is open. The temp used to be chmod'd at the end, so the whole payload sat in a 0644 file for the duration of the write.
- Walks a directory holding a dangling symlink, a FIFO and a regular file, and checks the first two are `PROVEN_FS_TYPE_OTHER`. They used to be reported as regular files - files a caller cannot open, or that block forever on a writer who never comes.
- In the same walk (RFC-0009 P-102, where most entries are answered from `d_type` without a stat): the dangling link and a link to the file are marked `is_symlink`, the FIFO and the regular file are not, the regular file carries its real size, a subdirectory is `DIR` and not a symlink, and a symlink to it is `DIR` and marked as one.
- Writes through a PRIVATE mapping, syncs, and requires `PROVEN_ERR_UNSUPPORTED`; then does the same through a SHARED mapping and requires the bytes to be on disk.

Note: POSIX-only; compiles to a skip on Windows. The `close()`-failure defect from the same audit cannot be provoked without an `LD_PRELOAD`, so it is pinned by the `[[nodiscard]]` on `proven_fs_close` instead - the compiler now refuses to let a write path ignore it.

Failure tip: inspect `proven_fs_copy` and `internal_write_file_atomic` in `fs/src/fs.c`, the `is_regular` mapping in `fs/platform/proven_sys_fs.c`, and `proven_mmap_sync`.

### `tests/test_contract_allocator_trait` - the trait means the same thing for every allocator

Intent: verify `alloc(0)`, `realloc(ptr, 0)` and over-aligned allocations answer identically for the heap and the arena, and that shrinking a non-tail block in a *full* arena still succeeds.

Note: the same function body runs against both allocators, which is the whole point of a trait. Before this, `alloc(0)` was `NOMEM` on the heap (a lie - nothing was out of memory) and `PROVEN_OK` with a live pointer on the arena; `realloc(ptr, 0)` returned NULL on one and a live pointer on the other, though the trait documents NULL; and asking an arena to make a block *smaller* could fail with `NOMEM`.

Failure tip: inspect `src/proven/heap.c`, `src/proven/arena.c`, and the contract in `include/proven/allocator.h`.

### `tests/test_regression_stream_partial_write` - partial writes, failed reads, and `{:f}`

Intent: verify a sink that accepts only part of a chunk receives every byte exactly once; that a read failure reaches the caller as `PROVEN_ERR_IO` rather than as a clean end of file; and that `{:f}` forces the fixed form at any magnitude.

Sub-checks:

- Drives a buffered writer over a sink that never accepts more than 700 bytes at a time, and checks the sink receives exactly the 6000-byte payload, in order. The first buffered writer kept the whole buffer after a partial write and re-sent it, so the sink received 10,096 bytes with the first 4096 duplicated.
- Drives `proven_writer_write_partial` over a sink that takes 8 bytes and then fails, and checks the caller is told both facts: the error, and the 8.
- Drives a buffered reader over a source that yields 4 bytes and then fails, and checks the second read reports `PROVEN_ERR_IO`. It used to report a clean EOF, making a file truncated by a disk error indistinguishable from a complete one.
- Checks `{:.1f}` on `1e20` and `{:.8f}` on `1e-7` contain no exponent, and that plain `{}` on `1e20` still chooses the shorter scientific spelling.

Note: all three defects were in code written the same day, and all three passed every test that existed - because every sink the tests used behaved perfectly. The bug in each case was a contract that only a well-behaved sink could honour.

Failure tip: inspect `writer_buffered_flush` and `reader_buffered_fill` in `io/src/stream_input.c`, and `never_scientific` in `float/src/float_format.c`.

### `tests/test_regression_fmt_spec_silently_wrong` - formatter specs that used to be silently wrong

Intent: verify `{:08}` zero-pads instead of eating the `0` as a width digit, and that a spec the argument cannot honour (hex on a double or a string) is rejected rather than ignored.

Note: both defects failed the worst way available - silently. `{:08}` on 42 produced `"      42"` and returned OK; `{:x}` on a double printed `3.500000` and returned OK. A spelling that is accepted and quietly does the wrong thing is worse than one that is rejected.

Failure tip: inspect the spec parser and the applicability guard in `fmt/src/fmt.c`.

### `tests/test_regression_fs_copy_to_self` - filesystem self-copy regression

Intent: verify copy-to-self and copy-to-hardlink-self fail without truncating or corrupting the file.

Sub-checks:

- Creates a source file with known content.
- Attempts to copy the file to the same path and expects `PROVEN_ERR_INVALID_ARG`.
- Reads the file back and verifies size and contents are unchanged.
- Creates a hard link to the same file when supported.
- Attempts to copy across the hard-linked paths and expects failure without corruption.

Failure tip: inspect same-file detection and open/truncate ordering in filesystem copy code. The destination must not be opened with truncation before proving it is not the same file as the source.

### `tests/test_regression_fs_slurp` - filesystem whole-file read/write

Intent: verify whole-file reads go to EOF rather than to a pre-measured size, and that the whole-file write entry points round-trip.

Sub-checks:

- Round-trips a regular file through `proven_fs_write_file` and `proven_fs_read_all`.
- Verifies `proven_fs_write_file` truncates a longer existing file.
- Verifies an empty file reads as `{NULL, 0}` with `PROVEN_OK`.
- Reads a source whose size cannot be known up front (`/proc/self/status`, whose `st_size` is 0) and requires a non-empty result. Skipped where the path is unavailable.
- Verifies `proven_fs_read_all_u8str` is valid and counted, including for an empty file.
- Verifies `proven_fs_write_file_atomic` replaces the contents, creates a missing target, and leaves no temp file behind.
- Verifies `proven_fs_read_all_bounded` reads a file of exactly `max_bytes`, refuses one byte more with `PROVEN_ERR_OUT_OF_BOUNDS` without allocating a buffer, reads an empty file under a bound of 0, and - on POSIX - refuses `/dev/zero` at a 4096-byte bound without the buffer growing past it and `/proc/self/status` under a 1-byte bound (RFC-0009 S-003).
- Verifies an invalid allocator and a missing path are rejected as values.

Failure tip: `proven_fs_size` reports 0 for anything that is not a regular file, so the reported size may only seed the read capacity - never bound the read. Inspect `internal_slurp_path` and `internal_read_to_eof` in `fs/src/fs.c`.

### `tests/test_regression_fs_staging_names` - random staging names

Intent: verify that leftover or planted staging files never block an atomic or durable whole-file write (RFC-0009 D-001).

Sub-checks:

- `proven_fs_is_staging_name` accepts `.pvtmp` plus 13 characters from `0-9a-v` and the old `.pvtmp` plus two digits, and refuses a character outside the alphabet, upper case, a wrong length, a bare suffix and an ordinary name.
- With the eight old fixed names `<path>.pvtmp00` .. `07` present (the reproducer), both `proven_fs_write_file_atomic` and `proven_fs_write_file_durable` succeed.
- With 64 more names of the new shape planted, 32 atomic writes in a row succeed, and the planted files keep their contents.
- Afterwards exactly the 72 planted names have the staging shape: no write left its own.
- A write into a missing directory is `PROVEN_ERR_NOT_FOUND` at once, not retried.

Failure tip: inspect `internal_write_file_atomic` and `internal_tmp_bits` in `fs/src/fs.c`. A failure past the planted names means the suffix is predictable again; a higher staging count means a rename or cleanup path lost its temp file.

### `tests/test_regression_fs_refusal_codes` - refusal codes for directory, mode, link and lock calls

Intent: verify that `proven_fs_mkdir`, `proven_fs_rmdir`, `proven_fs_chmod`, `proven_fs_link`, `proven_fs_lock` and `proven_fs_rename` say which refusal they met instead of `PROVEN_ERR_IO` for all of them, and that `proven_fs_mkdir_all` creates a whole path.

Sub-checks:

- The reproducer: the second `proven_fs_mkdir` of one path is `PROVEN_ERR_EXISTS`. So is a mkdir over a file; a mkdir under a missing parent is `PROVEN_ERR_NOT_FOUND`.
- `proven_fs_rmdir` of a missing name is `PROVEN_ERR_NOT_FOUND`; of a directory that is not empty it is `PROVEN_ERR_INVALID_STATE`, as is `proven_fs_remove` of it, and the directory stays.
- POSIX, where a second file system is found (`/dev/shm`, `/tmp`, `/var/tmp`): a hard link and a rename across file systems are `PROVEN_ERR_UNSUPPORTED`, and the rename leaves its source. Skipped with a reason otherwise, and on Windows.
- `proven_fs_chmod`, `proven_fs_link` and `proven_fs_rename` of a missing name are `PROVEN_ERR_NOT_FOUND`; a hard link onto a name that is taken is `PROVEN_ERR_EXISTS`.
- A lock held by someone else and asked for with `wait == false` is `PROVEN_ERR_BUSY`. The first holder is a child process on POSIX, where record locks belong to the process, and a second handle on Windows, where they belong to the handle.
- POSIX, not as root: a mkdir inside a `0555` directory is `PROVEN_ERR_PERMISSION`, and so is `proven_fs_mkdir_all` through it. Skipped with a reason where the filesystem does not honour the mode.
- `proven_fs_mkdir_all` creates four missing levels in one call, is `PROVEN_OK` when repeated, creates one level under an existing parent, accepts a trailing and a doubled separator and `.`, answers `PROVEN_ERR_EXISTS` for a file at the last name or in the middle of the path and leaves the file a file, and answers `PROVEN_ERR_INVALID_ARG` for the empty path.
- `proven_fs_mkdir_all` with an absolute path creates two missing levels and is `PROVEN_OK` when repeated; the root (`/`, or the drive root on Windows) is `PROVEN_OK`. On Windows an extended-length `\\?\` path and a UNC path through the drive's administrative share are created too; the UNC case is skipped with a reason where that share cannot be reached.

Failure tip: inspect `path_refusal` and the `*_checked` functions in `fs/platform/proven_sys_fs.c`, then `internal_err_from_refusal` and `proven_fs_mkdir_all` in `fs/src/fs.c`. `PROVEN_ERR_IO` where a reason is expected means the platform reason was dropped; `PROVEN_OK` over a file means `proven_fs_mkdir_all` stopped asking what is there.

### `tests/test_regression_platform_text` - platform text: environment values and directory names

Intent: verify text that comes from the platform follows the strict-text rule, and that an empty environment value is not an error (RFC-0009 D-002, D-003).

Sub-checks:

- A variable set to the empty string reads as `PROVEN_OK` with length 0; once unset it is `PROVEN_ERR_NOT_FOUND`. (On Windows it read as `PROVEN_ERR_IO`.)
- A value holding a lone surrogate (Windows) or bytes that are not UTF-8 (POSIX) is `PROVEN_ERR_INVALID_ENCODING`; a valid UTF-8 value reads back exactly.
- In a directory holding `good.txt` and an entry whose name is not valid text, `proven_fs_dir_next` reports the bad entry once as `PROVEN_ERR_INVALID_ENCODING` with an empty name and its type filled in, and still lists `good.txt`.
- `proven_fs_list` on that directory is `PROVEN_ERR_INVALID_ENCODING` as a whole.
- `proven_fs_walk_next` reports the bad entry once, naming the directory it is in, and goes on.
- The directory part is skipped, and says so, where the filesystem refuses such a name.

Failure tip: inspect `platform/proven_sys_env.c`, `proven_env_get` in `src/proven/env.c`, `proven_sys_fs_dir_step`, and `internal_dir_step_text` and the walk in `fs/src/fs.c`. A `U+FFFD` or raw bytes coming back as `PROVEN_OK` is the defect.

### `tests/test_regression_scanner_rollback` - scanner rollback after a failed scan

Intent: verify a scan that fails on an oversized token restores the stream exactly - dropping no byte and duplicating none.

Sub-checks:

- Scans a token successfully, then snapshots the bytes the scanner holds unconsumed.
- Scans a token too large for the scanner buffer and requires failure.
- Requires the unconsumed bytes after the failure to match the snapshot in both count and content.
- Requires a retry of the oversized token to fail the same way, not succeed from stale bytes.
- Scans the same file with a buffer large enough and requires every token to come back in order.

Failure tip: `scanner_fill` compacts the buffer (it memmoves unconsumed bytes to the front and resets the cursor). A snapshot taken before compaction cannot be written back afterwards without accounting for how far the contents moved. Inspect the rollback in `proven_sysio_scanner_scan_v2_impl`.

### `tests/test_regression_sort_duplicates` - sort on duplicate keys

Intent: verify `proven_array_sort` stays sub-quadratic on duplicate and degenerate input.

Sub-checks:

- 20,000 all-equal keys: comparison count must stay below 40n. A two-way partition that sends equal elements to one side needs ~2x10^8 comparisons here.
- 20,000 keys drawn from 8 distinct values: comparison count below 60n.
- Sorted, reverse-sorted, and organ-pipe orderings: comparison count below 60n each - the classic quicksort killers, bounded by median-of-three plus the heapsort depth fallback.
- 48-byte elements with a payload tied to the key, to catch a torn bulk swap.

Note: this suite counts comparisons, not wall-clock time. A timing threshold is a flaky test on a shared machine; the comparison count is exactly what blew up.

Failure tip: inspect the partition in `src/proven/algorithm.c`. Equal elements must be collected into a run that is final and never recursed into.

### `tests/test_regression_time_fmt_neg_year` - `u8` and `u16` agree on zero-filled negative years

Intent: verify `proven_time_u8_fmt` and `proven_time_u16_fmt` render the same string for a zero-filled negative year - `{year:0>4}` of `-44` is `"-044"` in both, with the sign counted toward the field width like `printf %0Nd` - and that positive years still agree.

Failure tip: inspect `proven_time_u16_fmt` in `src/proven/time.c`. It delegates to the u8 path and widens, so the sign counts toward the pad width. The old hand-rolled u16 path padded to full width THEN prepended the sign, one column wider than the fmt.h-based u8 path.

### `tests/test_regression_base64_decoded_size` - Base64 decode sizing round-trips its own output

Intent: verify `proven_base64_decoded_size` is an upper bound for UNPADDED input too (so the library can decode its own base64url output into a `decoded_size()`-sized buffer), and that `proven_base64_decode` / `proven_hex_decode` refuse a `{out=NULL, out_cap>0}` argument with `INVALID_ARG` rather than storing through NULL, matching the encoders.

Failure tip: inspect `proven_base64_decoded_size` (`(n+3)/4*3`, not `(n/4)*3`) and the NULL-out guards in `src/proven/encode.c`. Found by the standing audit; the unit test missed the sizing by using one oversized buffer.

### `tests/test_regression_v26_05` - v26.05 regressions

Intent: protect historically fixed issues in map rehashing, formatting, scanning, aliasing, and environment handling.

Sub-checks:

- Map self-payload rehash: inserting a value pointer that points inside the map must not corrupt the new value during rehash.
- Map existing-key update before rehash: updating an existing key must not incorrectly grow or lose the value.
- Map large-value rehash allocation tracking: rehash must allocate/free scratch exactly as expected for large values.
- Formatter self `STR_VIEW` grow: formatting from a view into the destination must handle aliasing safely.
- Formatter self `CSTR` grow invalid-arg: unsafe self C-string aliasing should be rejected.
- Formatter huge argument index: very large explicit indexes must fail safely.
- Formatter many args without alias: large argument arrays must not overflow stack or internal accounting.
- Formatter many args with alias scratch: alias-safe scratch paths must allocate and release scratch correctly.
- Scanner invalid cursor: invalid scan state must not be treated as success.
- Buffer append overlap: `test_unit_buffer_u8str_basics` checks that `proven_buf_append()` preserves overlapping source views with move semantics instead of corrupting the appended bytes.
- Array/string self-alias grow: grow operations must not corrupt when source and destination overlap in documented ways.
- `PROVEN_ARG_CSTR_N` safety bounds: C-string-with-length arguments must respect the caller-supplied bound.
- Environment large value: environment values larger than a small stack buffer must be read through dynamic allocation.

Failure tip: this file is intentionally a set of historical tripwires. Do not collapse it into broad smoke coverage. Read the failing sub-check name printed in the log and inspect the corresponding source module.

### `tests/test_regression_v26_07` - v26.07 regressions

Intent: protect the counted strings, datetime formatting, and pool init defects.

Sub-checks:

- Reserve, format and wide append leave poisoned spare storage untouched.
- Empty growth needs no allocation.
- A `proven_datetime_t` with year `-1` renders as `-0001-...`, and `INT32_MIN` renders correctly.
- A `proven_pool_init` whose bin allocation fails leaves `bin_cap == 0`, so the free trait cannot write through a null bin.

Note: the string checks allocate from an arena over deliberately poisoned backing memory. Allocators do not return zeroed memory, and on a quiet heap a fresh block is often zero by luck - which is exactly why these defects went unnoticed.

Failure tip: each section names one area - `proven_u8str_reserve` in `u8str.c`, the growth branch and `PROVEN_ARG_DATETIME` case in `fmt.c`, the init ordering in `pool.c`.

## Portability tests

Freestanding builds, cross-target builds, source-level platform contracts, and the build driver's own standard probe. Most of these cannot be *run* on the host, so they check what can be checked: that the code compiles, links where configured, and keeps its platform branches intact.

### `tests/test_portability_net_boundary` - the network code on public headers only

Intent: verify that the network code - the TLS and QUIC engines, HTTP/1.1, 2 and 3, WebSocket, SSE, sockets and the loop - includes nothing of the rest of the library but its public headers, so that it can be built as a library of its own (RFC-0043).

Sub-checks:

- Every network source and every header private to the network code: each quoted `#include` is a `proven/` header or one of the network code's own (`proven_internal_tls.h` and the like, `proven_sys_net.h`, `proven_sys_net_mem.h`); `proven_internal_crypto.h`, `proven_internal_der.h` and the base platform headers are named as failures.
- Every source in `build_sources.inc` named like a network unit (`tls`, `quic`, `h2`, `h3`, `qpack`, `hpack`, `http`, `ws`, `sse`, `net`, `loop`) is on the test's list, so a new one is checked too.

Failure tip: use the public API (`aead.h`, `kex.h`, `sign.h`, `der.h`) instead of the internal header named; if the public API lacks something, publish it first.

### `tests/test_portability_module_boundary` - the crypto and codec libraries on public headers only

Intent: verify that proven_crypto (`crypto/`) and proven_codec (`codec/`) include only the base library's public headers and their own, and that the base library includes nothing of either, so that each can be built and taken alone on the base (RFC-0045).

Sub-checks:

- Every crypto source, header and platform file: each quoted `#include` is a base public header, a crypto public, private or platform header, `proven.h` or `proven_crypto.h` - a codec or network header, or one private to the base, is a failure.
- Every codec file likewise with codec's own and `proven_codec.h`.
- Every base file (`src/proven`, `include/proven`, `include`, `platform`): no crypto or codec header of any kind; `include/proven.h`'s optional includes of `proven_crypto.h` and `proven_codec.h` are the one exception.
- Every locale file (`locale/src`, `locale/include/proven`, `locale/include`) includes only its own headers and the base's public ones; no base file includes one but `proven.h`, optionally.
- Every math file (`math/src`, `math/include/proven`, `math/include`) likewise with math's own and `proven_math.h`; no base file includes one (`proven.h`'s optional include of `proven_math.h` excepted).
- No file left in `src/proven` named like a crypto, codec or math unit (`crypto`, `aead`, `aes`, `kex`, `dh`, `sign`, `der`, `cert`, `hmac`, `hash_legacy`, `sha2`, `deflate`, `zstd`, `brotli`, `float_ops`, `float_math`).
- Breaks caught (each run once): `proven/sha2.h` included from `src/proven/map.c`; `proven/zstd.h` included from `crypto/src/hmac.c`.

Failure tip: crypto or codec code uses the base library's public API; base code must not need either library - move the code instead.

### `tests/test_portability_source_contracts` - source portability contracts

Intent: guard platform branches and documentation/test-output contracts that may not be executable on the current host.

Sub-checks:

- Checks Windows directory open allocation guards before `FindFirstFileW` use.
- Checks Windows `FILETIME` to Unix time conversion uses the correct epoch delta and underflow guard.
- Checks POSIX mmap stores offsets in `off_t` and rejects truncation.
- Checks Windows append mode uses `FILE_APPEND_DATA` rather than a one-time seek-to-end emulation.
- Checks the Windows fixes from the first native full-suite run (B-035): remove falls back to `RemoveDirectoryW` for an empty directory, both read paths map `ERROR_BROKEN_PIPE` to EOF, positioned I/O requires `FILE_TYPE_DISK`, and pread/pwrite restore the file position.
- Checks Windows environment key conversion sizes the wide buffer dynamically rather than using a fixed 255-byte stack buffer.
- Checks public environment lookup no longer rejects large keys through a fixed C key buffer.
- Checks 32-bit Linux `_llseek` uses a 64-bit result buffer.
- Checks the job system keeps a single admission state and explicit begin/end submit helpers.
- Checks idle workers wait on the PAL counting semaphore, submission and close
  post retained permits, POSIX uses a condition-variable wait, and Windows uses
  a kernel semaphore.
- Checks `nob.c` keeps structured test metadata and emits standard begin, intent, failure-hint, failure, and pass log lines.
- Checks `nob.c` and the test share one preprocessed dependency manifest, and every header in the declared library, PAL, test, and example roots is active in it.
- Checks the test-catalog gate uses the portable directory iterator instead of POSIX-only `dirent.h`.
- Checks this `TEST.md` documents failure tips, sub-checks, and the log format.
- **RFC-0008 H-005**: the Windows rename replaces an existing destination (`MoveFileExW` with `MOVEFILE_REPLACE_EXISTING`), does not fall back to a cross-volume copy, and does not delete the destination first. `MoveFileW` fails outright when the destination exists, so on Windows the *first* whole-file atomic write to a name succeeded and every write after it failed. Deleting first would open an interval in which the name does not exist, which is the one thing an atomic replacement exists to prevent.
- **RFC-0008 H-006**: the Windows entropy length is planned in chunks the backend accepts instead of being cast whole to `ULONG`, and a failed chunk fails the whole call rather than falling back to a PRNG. Above `ULONG_MAX` that cast narrowed silently - a request for exactly 2^32 bytes asked the OS for **zero** - and success for the short request was returned as success for the whole buffer, leaving untouched bytes to be read as fresh entropy.
- The chunk planner itself is exercised, not just grepped: 0, 1, limit-1, limit, limit+1 and 2*limit+1 against a reduced artificial limit, plus a whole plan walked to check it covers the buffer with no gap and no overlap. A reduced limit is what makes those boundaries testable without allocating gigabytes or constructing a pointer outside a real object.

Note on the two Windows rows: neither is a runtime result. This host has never run a Windows binary. What it has is `./nob cross`, which compiles both Windows targets, and these source contracts. Both defects stay open for native verification.
- Every function named `*_internal` / `*_impl` declared in a public header (from the header manifest, the alias layer aside) is on a closed list of seven and is marked MACRO SUPPORT within the lines above it; all seven are still declared (RFC-0009 X-004; a planted eighth is caught).
- `nob.c` takes its library sources from `build_sources.inc` (listed in the header manifest, so a change invalidates outputs) and keeps no hand-written list of hosted-only sources (RFC-0009 X-005).

Failure tip: source-contract tests should stay narrow. If a source pattern changes legitimately, update the contract to the new safe pattern in the same commit as the source change and explain it in docs.

### `tests/test_portability_cross_compile_smoke` - cross compile smoke

### `tests/test_portability_cross_link_smoke` - cross link smoke

### `tests/test_portability_freestanding_nocrt_link` - freestanding no-CRT link

Intent: prove the freestanding runtime contract (B-034) by linking, for every freestanding cross target, all freestanding library objects with a program that supplies only `memcpy`, `memmove`, `memset` and `memcmp`, using `-nostdlib -nostartfiles -static` and the compiler support library (`-lgcc`). A static link fails on any unresolved symbol, so success means nothing else is needed. The executable is never run.

Failure tip: the linker names the undefined symbol. Route it through the platform layer, or name it as a required service in the freestanding guide - not both silently.

### `tests/test_portability_float` - float portability

Intent: verify scan and format float conversion paths stay double-only and keep target-deterministic behavior without long double dependence.

Failure tip: inspect fmt/src/scan_float.c and fmt/src/fmt.c if long double returns, casts, or target-specific float drift reappear.

### `tests/test_portability_nob_std_probe` - build driver standard probe

Intent: verify nob probes -std=c23 first and falls back to -std=c2x when the compiler rejects c23, using isolated per-run temp directories and PID-scoped probe files so parallel runs in one checkout do not collide.

Failure tip: inspect nob.c standard-flag selection and toolchain probing if the fallback does not trigger.

### `tests/test_portability_compile_nobrotli` - PROVEN_NO_BROTLI leaves the Brotli decoder out

Intent: verify the promise `PROVEN_NO_BROTLI` makes to a consumer who wants the library smaller: no Brotli decoder and no 122,784-byte dictionary. The suite is built without the macro, so nothing else would notice it breaking.

Sub-checks:

- Every source in `build_sources.inc` compiles with the host compiler and `-DPROVEN_NO_BROTLI -Wall -Wextra -Werror`.
- A program that includes `proven.h` and `proven/alias_xcv.h` links against that build and runs, `brotli.h` was not included, and a blocking HTTP client made with `decompress_brotli` is `PROVEN_ERR_UNSUPPORTED`.
- No object of that build defines or references `proven_brotli_*` or `brotli_*` (the dictionary and its tables).

The fixture runs the host compiler through `/bin/sh` and is skipped on Windows.

Failure tip: inspect the `PROVEN_NO_BROTLI` guards in `include/proven.h`, `codec/src/brotli.c` and `net/src/http_coding.c`.

### `tests/test_portability_compile_nohttp3` - PROVEN_NO_HTTP3 leaves QUIC and HTTP/3 out

Intent: verify the promise `PROVEN_NO_HTTP3` makes (RFC-0017 B-10): QUIC, QPACK and HTTP/3 left out of the library. Since v0.65.0 that is QUIC packet protection, the transport parameters, the TLS engine's QUIC mode, the packet and frame codec, the connection, QPACK, the HTTP/3 connection, and the event server's and the event client's HTTP/3 - 140,086 bytes at `-O2` on x86-64. The suite is built without the macro, so nothing else would notice it breaking.

Sub-checks:

- Every source in `build_sources.inc` compiles with the host compiler and `-DPROVEN_NO_HTTP3 -Wall -Wextra -Werror`.
- A program that includes `proven.h` and `proven/alias_xcv.h` links against that build and runs, and its TLS client writes a ClientHello; an event server or client asked for `http3` is `PROVEN_ERR_UNSUPPORTED`.
- No object of that build defines or references `proven_quic_*`, `proven_tls_quic_*`, `proven_qpack_*`, `proven_h3_*`, `proven_http_event_h3_*`, `proven_http_event_alt_svc_` or `proven_http_event_client_h3_*`.

The fixture runs the host compiler through `/bin/sh` and is skipped on Windows.

Failure tip: inspect the `PROVEN_NO_HTTP3` guards in `net/src/quic_crypto.c`, `quic_frame.c`, `quic_conn.c`, `qpack.c`, `h3_conn.c`, `http_event_h3.c`, `http_event.c`, `http_event_h2.c`, `http_event_client_h3.c`, `http_event_client.c`, `proven_internal_quic.h`, `proven_internal_h3.h`, `proven_internal_http_event.h` and `tls13.c`.

### `tests/test_portability_compile_nonet` - PROVEN_NO_NET leaves the socket layer out

Intent: verify the promise `PROVEN_NO_NET` makes to a consumer who wants no sockets. The suite is built without the macro, so nothing else would notice it breaking.

Sub-checks:

- Every source in `build_sources.inc` compiles with the host compiler and `-DPROVEN_NO_NET -Wall -Wextra -Werror`.
- A program that includes `proven.h` and `proven/alias_xcv.h` links against that build and runs, and `net.h` was not included.
- No object of that build defines or references `proven_net_*`, `proven_transport_*`, `proven_sys_net_*` or a socket call.

The fixture runs the host compiler through `/bin/sh` and is skipped on Windows.

Failure tip: inspect the `PROVEN_NO_NET` guards in `include/proven.h`, `net/src/net.c` and `net/platform/proven_sys_net.c`.

### `tests/test_portability_nob_clean` - build driver clean

Intent: verify `./nob clean` removes the selected build root and nothing else: `.`, `/`, a path with `..` and a directory without the `.proven-build-root` marker are refused with nothing deleted, and a symlink inside a marked root is removed without its target being entered.

Failure tip: inspect `clean_build_root`, `build_root_path_is_safe` and `remove_tree_no_follow` in nob.c; a surviving target means links are removed, never followed.

## Documentation tests

The documentation is checked by the build, not by eye: every public function has an alias, every example the manual prints is a program that compiles and runs, and no example drifts from its chapter.

### `tests/test_docs_manual_claims` - every factual claim the new chapters make is true

Intent: the manual makes **claims**, and each is a proposition that is either true or false. Prose cannot be test-driven; a claim can be *tested*. You write the assertion the sentence implies, and the build decides whether the sentence is still true.

This is what `test_docs_manual_ch08_contracts` does for the scanner chapter, done for the modules added this cycle. It exists because prose ages worst of anything in a repository: the README said "`proven` exposes no fsync" for a month after `proven_fs_sync` shipped, and nothing objected - because nobody had written down what that sentence was asserting.

Sub-checks (each quotes the claim it tests): the CRC-32 check value the chapter's interoperability promise rests on; chained `crc32_update` equalling the one-shot, because the chapter tells readers they may store the intermediate value and resume; `PROVEN_SHA256_SIZE`; the standard SHA-256 of `"abc"` and its 64-character hex; the streaming digest equalling the one-shot ("depends only on the bytes, never on how they were chunked"); base64url emitting no padding; both alphabets decoding, padded or not; `decoded_size` being an upper bound for unpadded text; a refused encode writing **nothing**; whitespace being `INVALID_ENCODING` rather than skipped; a stray character committing nothing; seed 0 not being degenerate; an unseeded generator presenting an **invalid** trait and yielding zeros; `rng_below` respecting its bound; `rng_f64` never returning 1.0; an inverted range returning `lo`; a line that **exactly fills** the buffer being returned while a longer one is refused.

**The rule for adding to this file:** when you write a sentence a reader could act on - a value, a boundary, a refusal, a guarantee - write the assertion for it here. If you cannot state the assertion, the sentence is too vague to be in the manual.

Failure tip: the claim is named. Either the code changed and the manual did not, or the manual was wrong when it was written - decide which before changing either.

### `tests/test_docs_test_catalog` - the test catalog matches the build

Intent: verify every test registered in `nob.c` has one entry in this file, every registry contains unique paths, `regression_tests[]` is a hosted subset with exactly the membership listed above, and all published suite, tree, and filename-class counts match the registries and test files.

Failure tip: a failure names the missing test, duplicate path, stale subset member, or stale count. Reconcile this catalog with every registry array and `tests/test_*.c`; do not update a list or total independently. Ten registered tests once had no entry, three full-suite entries were duplicated, the regression list omitted twenty members, and the headline and class counts had drifted because the old gate ignored those values.

### `tests/test_docs_alias_completeness` - alias layer completeness

Intent: verify every public `proven_*` function has an `xcv_*` alias in `include/proven/alias_xcv.h`.

Sub-checks:

- Parses every header in `include/proven/` (excluding the alias header itself) for public function declarations.
- Requires each one to appear as the target of an `xcv_*` alias; names any that do not.

Note: `tests/test_docs_alias_smoke` only checks that a hand-picked subset of aliases compiles. It cannot notice a *missing* alias, which is how 25 public functions ended up with none. This test closes that gap: adding a public function without an alias now fails the build.

Failure tip: add `#define xcv_<name> proven_<name>` to `include/proven/alias_xcv.h`, keeping the file alphabetical. A half-covered alias layer fails at the caller's call site, not here.

### `tests/test_docs_alias_smoke` - alias layer smoke

Intent: verify the public XCV alias layer compiles and maps representative aliases to canonical proven APIs.

Sub-checks:

- Uses native integer scan aliases.
- Uses scan function aliases.
- Uses formatting argument aliases.
- Uses macro aliases that are expected to stay available for the alias layer.

Failure tip: inspect `include/proven/alias_xcv.h` and `tests/test_docs_alias_smoke.c`. When public symbols are added, renamed, or removed, update the alias header and this smoke test together.

### `tests/test_docs_manual_ch08_contracts` - manual chapter 8 scanner contracts

Intent: verify every behaviour manual chapter 8 states as fact about the scanner is actually true - error codes, cursor restoration on failure, decimal-only integers (`0x10` is zero), the overflow/underflow asymmetry, and the non-transactional structural scan.

Note: prose is where a contract goes to drift. Chapter 8 makes 18 factual claims about the scanner; this test makes each one executable. A false claim fails the build and names itself.

Failure tip: find the named claim in the manual's chapter 8 (Formatting and scanning) and decide which side is wrong before changing either.

## Differential tests

Correctness against an independent oracle - the host libc, or a corpus with known-good answers. These catch what a self-written expectation cannot: a wrong belief held consistently by both the code and its test.

### `tests/test_differential_float_corpus_f32` - float upgrade corpus float32 coverage

Intent: verify the upgrade corpus source also keeps the documented float32 shortest literals pinned alongside the existing float64 cases.

Failure tip: inspect tests/test_differential_float_corpus_f64.c if the float32 corpus section disappears or drifts from the documented literals.

### `tests/test_differential_float_corpus_f64` - float upgrade corpus

Intent: verify the representative exact-range, subnormal-boundary, and shortest-format corpus stays pinned to the documented spellings while the float upgrade remains staged.

Failure tip: inspect fmt/src/scan_float.c and float/src/float_format.c if a representative corpus value changes bit pattern or shortest spelling.

### `tests/test_differential_float_host_oracle_f32` - float host oracle float32

Intent: verify representative finite float32 fixed-format rendering matches the platform C library on the same inputs without sharing implementation code.

Failure tip: inspect float/src/float_format.c if the float32 fixed formatter stops matching the host oracle corpus.

### `tests/test_differential_float_host_oracle_f64` - float host oracle

Intent: verify representative finite float parsing and simple fixed-format rendering match the platform C library on the same inputs without sharing implementation code.

Failure tip: inspect fmt/src/scan_float.c and float/src/float_format.c if the host oracle and library disagree on the representative finite corpus.


## Stress tests

Concurrency under a sanitizer, over enough iterations to make a race likely rather than theoretical.

### `tests/test_differential_find_last_oracle` - find_last against a brute-force oracle

Intent: verify `proven_u8str_view_find_last` against a memcmp-at-every-position oracle across all of its paths.

Sub-checks:

- 120,000 fixed-seed cases: dense 1-4 symbol alphabets, single-byte runs, the periodic `"aab"` haystack and arbitrary bytes; needles of 1, 64 and 65 bytes (the path boundaries), 65-214 bytes (the reverse Two-Way range) and random lengths; needles copied from the haystack so matches occur. The share of cases with a match is printed and must exceed a quarter.
- Planted defects each failed it before it was trusted: unreversed Shift-Or masks, skipping a whole needle past a match, a 65-byte needle sent to Shift-Or (RFC-0005), and for B-024 an inverted Two-Way periodicity flag, a Two-Way result off by one, and an anchored scan that stops at its first failed candidate.

Failure tip: inspect `proven_u8str_view_find_last`. The printed needle length and shape name the path: 1 byte scan; 2-64 on shapes 0-2 backward Shift-Or, on shape 3 the anchored scan; 65+ on shapes 0-2 reverse Two-Way.

### `tests/test_stress_job_concurrency` - job queue stress

Intent: verify the job queue tolerates concurrent producers and a close racing
active submitters, drains every accepted job exactly once, and releases every
parked worker.

Failure tip: run this under TSAN first; inspect queue admission,
publish-before-post ordering, semaphore permit accounting, and close wakeups if
a slot count drifts or a producer stalls.


## Regression subset

`./nob regression`, `./nob regression-asan`, and `./nob regression-ubsan` currently run:

- `tests/test_regression_v26_05`
- `tests/test_unit_map_owned_key`
- `tests/test_contract_map_hardening`
- `tests/test_contract_pool_misuse`
- `tests/test_contract_public_structs`
- `tests/test_regression_fs_copy_to_self`
- `tests/test_regression_fs_slurp`
- `tests/test_regression_fs_staging_names`
- `tests/test_regression_fs_refusal_codes`
- `tests/test_regression_scanner_rollback`
- `tests/test_regression_v26_07`
- `tests/test_regression_sort_duplicates`
- `tests/test_regression_scanner_float_split`
- `tests/test_regression_time_fmt_neg_year`
- `tests/test_unit_time_fmt_u16_parity`
- `tests/test_regression_scanner_short_read`
- `tests/test_regression_float_exact_pow5`
- `tests/test_regression_job_permit_starvation`
- `tests/test_regression_float_parse_concurrency`
- `tests/test_regression_map_churn`
- `tests/test_contract_sort_alignment`
- `tests/test_contract_allocator_trait`
- `tests/test_regression_fs_walk_errors`
- `tests/test_regression_fs_review_0090`
- `tests/test_unit_random`
- `tests/test_unit_rng`
- `tests/test_unit_map_keyed`
- `tests/test_unit_hash`
- `tests/test_unit_hash_legacy`
- `tests/test_unit_fs_walk`
- `tests/test_regression_fs_backslash_parent`
- `tests/test_regression_job_seq_wrap`
- `tests/test_regression_fs_private_staging`
- `tests/test_regression_fs_perms_and_types`
- `tests/test_regression_stream_partial_write`
- `tests/test_regression_fmt_spec_silently_wrong`
- `tests/test_portability_source_contracts`

Intent: provide a short feedback loop for bug-fix work without running every hosted example and container test.

What it checks:

- Historical behavioral bugs remain fixed.
- Filesystem destructive edge cases remain protected.
- Float parsing, scanner refill, and formatting regressions remain covered.
- Allocator, map, sort, random, hash, and concurrency contracts stay in the short loop.
- Source-level portability contracts and test-log/documentation contracts remain present.

Failure tip: a regression failure is usually more specific than a full-suite failure. Use the sub-check name and preserve the regression unless the underlying public contract is intentionally changed and documented.

### 34. `tests/test_contract_public_structs` - public array/map/filesystem contracts

Intent: verify corrupted public array and map structs fail safely and filesystem append-mode requests keep write intent explicit.

Sub-checks:

- Calls array reserve and push on an intentionally corrupted public struct and expects `PROVEN_ERR_INVALID_ARG`.
- Calls array destroy on a corrupted struct and checks that the visible fields are cleared after best-effort cleanup.
- Calls map reserve and set on an intentionally corrupted public struct and expects `PROVEN_ERR_INVALID_ARG`.
- Calls map destroy on a corrupted struct and checks that the visible fields are cleared after best-effort cleanup.
- Opens a file with append-plus-create, writes through the returned handle, and confirms POSIX append mode keeps write intent explicit.
- Confirms append plus truncation is rejected as `PROVEN_ERR_INVALID_ARG`.

Failure tip: inspect `src/proven/array.c`, `src/proven/map.c`, `fs/src/fs.c`, and `fs/platform/proven_sys_fs.c`. If a corrupted struct reaches an allocator callback or append behaves like read-only open, the public contract guard is missing.

### 34a. `tests/test_contract_map_hardening` - map borrowed-key hardening

Intent: verify borrowed U8 keys that point into internal map storage are rejected when debug validation or `PROVEN_HARDENED` is enabled.

Sub-checks:

- Inserts a normal external borrowed key and confirms it still works.
- Constructs a borrowed view that points into the map's own internal storage.
- Expects `PROVEN_ERR_INVALID_ARG` for that internal-storage key when the validation gate is active.

Failure tip: inspect the borrowed-key range guard in `src/proven/map.c` if an internal pointer is accepted or if ordinary borrowed keys stop working.

### 34b. `tests/test_contract_pool_misuse` - pool double-free hardening

Intent: verify the pool free trait catches repeated frees when debug validation or `PROVEN_HARDENED` is enabled.

Sub-checks:

- Installs a test panic handler.
- Allocates one fixed-size block through the pool allocator trait.
- Frees the block once successfully.
- Frees the same block again and expects the validation path to reach the panic handler when hardening or debug validation is active.

Failure tip: inspect `src/proven/pool.c`. The repeated-free check must remain gated on debug validation or `PROVEN_HARDENED`, and the test should only require the panic path when that gate is active.

## Freestanding tests

`./nob freestanding` currently builds the library with `PROVEN_FREESTANDING`, `PROVEN_FMT_NO_FLOAT`, `PROVEN_NO_U16STR`, and `-ffreestanding`, then runs five reduced tests.

### `tests/test_portability_freestanding_heap_stub`

Intent: verify the hosted heap allocator is not accidentally available in freestanding mode.

Sub-checks:

- Calls `proven_heap_allocator()` under `PROVEN_FREESTANDING`.
- Confirms the returned allocator is invalid because no default OS heap exists.
- Skips with an info line when compiled outside freestanding mode.

Failure tip: inspect `src/proven/heap.c` and platform heap guards. Freestanding code must not silently pull a hosted allocator.

### `tests/test_portability_compile_freestanding`

Intent: verify the reduced freestanding core can compile and link.

Sub-checks:

- Includes the public headers under freestanding flags.
- Links against the reduced object set selected by `nob.c`.

Failure tip: inspect `nob.c` source exclusion lists and public header feature guards. A hosted-only declaration may have leaked into freestanding builds.

### `tests/test_portability_compile_nofloat`

Intent: verify `PROVEN_FMT_NO_FLOAT` removes floating-point formatting dependencies without breaking the rest of formatting.

Sub-checks:

- Builds with no-float formatting enabled.
- Links the formatter without float-specific argument handling.

Failure tip: inspect `fmt/include/proven/fmt.h` and `fmt/src/fmt.c` for unguarded `float`, `double`, or math-helper references.

### `tests/test_portability_compile_nou16str`

Intent: verify `PROVEN_NO_U16STR` removes optional U16 string support without breaking core headers and linking.

Sub-checks:

- Builds the umbrella header and reduced object set with U16 support disabled.
- `utf.h` converts UTF-8 to raw `proven_u16` units there, as the freestanding guide says it does.
- Links successfully without `src/proven/u16str.c`.

Failure tip: inspect `include/proven.h`, `include/proven/u16str.h`, aliases, and the `nob.c` freestanding source list.

### `tests/test_portability_freestanding`

Intent: verify the actual freestanding core runtime behavior, not just compilation.

Sub-checks:

- Initializes allocator-backed arrays and sorts them.
- Binary-searches sorted array data.
- Exercises intrusive lists.
- Exercises bounded rings.
- Exercises hash maps.
- Exercises U8 strings and no-float formatting.
- Exercises scanner and scan-format behavior.
- Uses a deterministic panic hook for failure paths.

Failure tip: inspect only freestanding-safe modules first: memory, arena, pool when included, buffer, U8 string, array, ring, map, algorithm, scan, fmt without float, panic, and non-hosted math helpers. Any filesystem, mmap, sysio, environment, time, thread, or hosted heap dependency is a portability regression.

## Benchmarks

`./nob bench-float` runs all three benchmarks - the name is historical; it is not float-only:

- `tests/test_bench_primitives` - times the hashes, the encoders, and the two random generators.
- `tests/test_bench_float_parse_paths` - times the shared float parser, its wrapper, and the host `strtod` on path-oriented decimal corpora, and records dated output.
- `tests/test_bench_float_parse` - times the decimal parser against the host `strtod` on a mixed corpus. Like the round-trip test above, this file existed but was never registered; it is registered now.

Benchmarks are not correctness gates. A timing regression is a signal to investigate, not a build failure; a checksum drift is a correctness signal and must be.

### `tests/test_bench_primitives` - primitive throughput benchmark

Intent: time the hashes (FNV-1a, CRC-32, SipHash-2-4, SHA-256), the encoders (hex, Base64), and the two random generators (xoshiro256\*\*, ChaCha20) over a fixed buffer, folding each output into a checksum so the work is not optimised away.

Failure tip: if a checksum drifts the backend changed behaviour; if a timing regresses, inspect the module named by the backend label. See `primitives-benchmark.md`.

### `tests/test_bench_float_parse_paths` - float parse path benchmark

Intent: compare the shared float parser, wrapper, and host strtod on separate path-oriented decimal corpora and record dated docs output.

Failure tip: inspect float/src/float_parse.c, float/src/decimal_input.c, and the path-specific corpus split if the timing harness fails or any checksum drifts.

### `tests/test_bench_float_host` - float engine against the host C library

Intent: time parsing and formatting against `strtod`/`snprintf` on fixed-seed corpora, and check every result against the host in the same run.

- Parse: `%.6g`, shortest (~16 digit), `%.17g` and `%.25g` spellings of a normal-magnitude corpus; bits must equal `strtod`'s. The 25-digit spelling is past what a 64-bit mantissa holds, so it times the bounded long-input path.
- Format: shortest (timed against `%.17g`), `%f` with 6 digits, `%e` with 16, on normal-magnitude and uniform-bit-pattern corpora; `%f`/`%e` bytes must equal `snprintf`'s and shortest must round-trip. Every call's result is checked and the buffer cleared first - the first draft scored a failed call by the previous call's output.
- Rows in the shared benchmark format (`tests/proven_bench.h`) plus a proven/host ratio line per case.

Failure tip: any mismatch fails the run and is a correctness defect in `src/proven/float_*.c`; timing is recorded, not judged (the maintainers' benchmark records).

### `tests/test_bench_job` - job system idle cost and latency

Intent: record the job system's idle cost and wake latency (B-038) in the shared benchmark format.

- Idle CPU over 250 ms for 1, 2, 8 and 32 parked workers.
- Median and p99 submit-to-start latency: every worker parked, a 64-job burst, and saturated by four producers; saturated four-producer throughput.
- Ten thousand no-op jobs are counted; a lost job fails the run.

Failure tip: timings are compared with the budget in the maintainers' benchmark records, not asserted; a lost job is a defect in `src/proven/job.c`.

### `tests/test_bench_float_parse` - float parse benchmark

Intent: time the decimal parser against the host strtod on a mixed corpus and record the result.

Failure tip: inspect float/src/float_parse.c and float/src/decimal_input.c if a timing run regresses or a checksum drifts.

## Cross-build matrix

The matrix compiles `tests/test_portability_cross_compile_smoke.c` (or `tests/test_portability_freestanding.c` for freestanding targets) and links it with `tests/test_portability_cross_link_smoke.c`, which exists to prove the objects actually link - a header-only compile check would miss a missing symbol. Freestanding targets are also linked with no C runtime at all (`tests/test_portability_freestanding_nocrt_link.c`, stage `nocrt-link`).

`./nob cross` builds object files and smoke tests for available target compilers. The matrix currently includes:

- `native-gcc-hosted` through `gcc`
- `native-clang-hosted` through `clang`
- `linux-aarch64-hosted` through `aarch64-linux-gnu-gcc`
- `linux-armhf-hosted` through `arm-linux-gnueabihf-gcc`
- `linux-i686-hosted` through `i686-linux-gnu-gcc`
- `linux-i686-multilib-hosted` through `gcc -m32`
- `windows-x86_64-winapi` through `x86_64-w64-mingw32-gcc`
- `windows-i686-winapi` through `i686-w64-mingw32-gcc`
- `freestanding-arm-cortex-m4` through `arm-none-eabi-gcc -mcpu=cortex-m4 -mthumb`
- `freestanding-riscv64-elf` through `riscv64-elf-gcc`
- `freestanding-riscv64-unknown-elf` through `riscv64-unknown-elf-gcc`
- `freestanding-wasm32` through `clang --target=wasm32` (needs `wasm-ld`)

Hosted targets compile all hosted source files and `tests/test_portability_cross_compile_smoke.c`. Freestanding targets compile only freestanding-safe source files and `tests/test_portability_freestanding.c` as a smoke translation unit.

`freestanding-wasm32` differs in two ways, both because bare Clang for wasm32 ships no C library headers and no support library. It does not compile `tests/test_portability_freestanding.c`, which reports through `<stdio.h>`; its consumer-side check is the no-CRT link program, which includes `proven.h` and needs no hosted header. And that link supplies `__multi3` (the 128-bit multiply from compiler-rt's builtins) beside the four memory functions, where the other freestanding targets link `-lgcc`. `wasm-ld` refuses any other undefined symbol, so the link is the same evidence. The module is not executed by `./nob cross`. Because this target has no hosted headers at all, it is also the one that fails when a freestanding source includes one - three did until v0.9.0.

Failure tip: if the log says the compiler is missing, fix the build-server toolchain rather than the library. If the target probe fails, check sysroot, multilib headers, or target flags. If a later library source file fails, treat it as a real portability bug.

### 34. `tests/test_portability_nob_std_probe` - build driver standard probe

Intent: verify the build driver probes `-std=c23` first and falls back to `-std=c2x` when the compiler rejects the newer spelling.

Sub-checks:

- Creates a wrapper compiler that rejects `-std=c23`.
- Runs `./nob regression` with that wrapper as `-cc`.
- Confirms the build driver completes successfully after retrying with `-std=c2x`.
- Confirms the wrapper log records both the rejected c23 attempt and the accepted c2x attempt.

Failure tip: inspect nob.c standard-flag selection, build-hash construction, and the compiler/toolchain preflight checks if the fallback probe does not reach the c2x path.

### 35. `tests/test_portability_float` - float portability

Intent: verify scan and format float conversion paths stay double-only and keep target-deterministic behavior without long double dependence.

Sub-checks:

- Confirms `fmt/src/scan.c` no longer contains `long double` in the decimal conversion path.
- Confirms `proven_scan_scale_pow10` and `proven_scan_convert_decimal` use double-only scaling.
- Confirms `fmt/src/fmt.c` no longer contains `long double` in the float formatter path.
- Confirms `proven_fmt_normalize_scientific` uses double-only working values.
- Confirms representative formatting and scanning still produce the documented values for a carried scientific number and a round-trip-style decimal.

Failure tip: inspect `fmt/src/scan_float.c` and `fmt/src/fmt.c`. If the source-contract checks fail, the float portability cleanup regressed back to long double-dependent code. If the runtime checks fail, inspect the double-only conversion and normalization math first.

### 36. `tests/test_contract_float_module_layout` - float module scaffold

Intent: verify the shared decimal float helpers live in a dedicated internal translation unit and are not re-embedded inline inside `fmt/src/fmt.c` or `fmt/src/scan_float.c`, while the shortest-literal helper stays centralized with the shared float decimal code.

Sub-checks:

- Confirms `float/src/float_decimal.h` declares the shared ASCII parser, decimal conversion, scientific normalization, and shortest-literal helpers.
- Confirms `float/src/float_decimal.h` also declares the internal conversion metrics helpers used to distinguish fast paths from the exact fallback in tests.
- Confirms `float/src/decimal_input.c` defines the shared ASCII parser, exact midpoint comparison, decimal conversion, scientific normalization, shortest-literal helpers, and internal path counters.
- Confirms `float/src/decimal_input.c` includes the generated cached-power header and that `scripts/generate_float_decimal_tables.py` remains the documented source of that header.
- Confirms `fmt/src/scan_float.c` and `fmt/src/fmt.c` include `float_decimal.h` instead of defining the shared helper bodies inline, and that `float/src/float_format.c` calls the shared shortest-literal helpers instead of keeping the literal tables inline.
- Confirms `nob.c` compiles `float/src/decimal_input.c` as part of the library build.
- Confirms `THIRD_PARTY_NOTICES.md` records the clean-room status of the float parse rewrite.

Failure tip: inspect `float/src/decimal_input.c`, `float/src/float_decimal.h`, `float/src/float_format.c`, `fmt/src/scan_float.c`, and `nob.c` if the shared float helper scaffold drifts back into the scanner or formatter files.

### 37. `tests/test_unit_float_bits` - float bit extraction

Intent: verify the internal float bit helpers preserve the raw IEEE-754 bit patterns for `f32` and `f64` values.

Sub-checks:

- Confirms `proven_float_bits_f64()` preserves `+0.0`, `-0.0`, `1.0`, `+Inf`, and NaN payload bits.
- Confirms `proven_float_bits_f32()` preserves `+0.0f`, `-0.0f`, `1.0f`, `+Inf`, and NaN payload bits.
- Confirms the helpers return the raw object representation instead of normalizing or reinterpreting the values.

Failure tip: inspect `float/src/decimal_input.c` and `float/src/float_decimal.h` if the raw byte-copy helpers stop matching the object representation.

### 38. `tests/test_unit_u128_mul` - wide multiply helper

Intent: verify the shared 64x64 to 128-bit multiply helper returns exact high and low halves for representative operands.

Sub-checks:

- Confirms zero, one, power-of-two, and all-ones vectors produce the exact 128-bit product.
- Confirms a few asymmetric hand-computed vectors also match the reference product.
- Confirms the helper exposes the product in a stable high/low part structure for later float algorithms.

Failure tip: inspect `float/src/decimal_input.c` if the wide multiply helper stops matching the reference product.

### 38a. `tests/test_unit_float_parse_api` - float parse public API

Intent: verify the public locale-free float parser and `strtod`-style wrapper expose consumed-length, `endptr`, and range signaling over the shared exact backend, and read hexadecimal floats as C's `strtod` does.

Sub-checks:

- Confirms `proven_parse_double_ascii()` accepts valid decimal and special-value tokens and reports the consumed byte count.
- Confirms `proven_parse_double_ascii()` does not skip leading whitespace and rejects malformed exponent tails.
- Confirms `proven_strtod()` skips leading ASCII whitespace and leaves `endptr` at the first byte after the parsed token.
- Confirms hosted overflow and underflow cases report `ERANGE` while preserving signed infinity and signed zero behavior.
- Confirms internal conversion counters distinguish a Clinger hit, staged Eisel-Lemire hits across positive-exponent, negative-exponent, and subnormal representative inputs, and exact bigint fallback hits for representative uncertain inputs.
- Confirms the documented representative staged inputs currently finish through the shared cached-power product plan, while uncertain negative cases defer straight to the exact fallback.
- Confirms a significand longer than 19 digits whose 19-digit bounds round alike takes the fast path, and one whose bounds straddle a tie (`9007199254740993.00000000000000000001`) reaches the exact path and rounds up.
- Compares, bit for bit with `strtod`, every digit shape the one-pass reader handles: the 20-digit `u64` edge (`18446744073709551615` and `...616`), zeros before, inside and after the digits, a point at either end, long fractions and extreme exponents.
- Reads hexadecimal floats: twenty-six spellings with the value and length C's `strtod` gives (no exponent, a point at either end, leading zeros, more digits than a double holds, the smallest subnormal and the tie below it, ties to even both ways, an exponent past any range, a `p` with no digits not taken); `0x` with no hex digit after it read as the decimal `0`; and 200,000 doubles written exactly in hex, each six ways - as is, with a zero, with digits below the half, the half, and past it - read to the double the digits round to (on the half, the even one; past the largest double, `PROVEN_ERR_OVERFLOW`).
- A number too large for binary64, decimal or hexadecimal, is `PROVEN_ERR_OVERFLOW` from `proven_parse_double_ascii` with the signed infinity and its length (up to v0.107.3, `PROVEN_ERR_INVALID_ARG` with no length); `proven_strtod` reads hexadecimal floats too and sets `ERANGE` for one that underflows or overflows.

Failure tip: inspect `float/include/proven/float_parse.h`, `float/src/float_parse.c`, and `float/src/decimal_input.c` if the public parser seam or wrapper contract drifts.

### 38b. `tests/test_unit_float_rfc_0001_cases` - RFC-0001 parse audit

Intent: verify the decimal-to-binary64 rewrite still satisfies the explicit named cases from RFC-0001 (the RFC itself is a maintainers' record, not in the published repository; the cases it names are reproduced in the test).

Sub-checks:

- Confirms the basic RFC finite corpus parses and matches the host oracle.
- Confirms `inf`, `infinity`, `nan`, signed infinity, and signed NaN payload spellings parse through the public ASCII seam.
- Confirms the `2^53` boundary corpus and a true-min midpoint below/exact/above triplet obey round-to-nearest, ties-to-even.
- Confirms DBL_MAX, DBL_MIN, the largest subnormal, the normal/subnormal boundary, and the smallest subnormal still parse to the expected binary64 values.
- Confirms a 110-digit significand plus huge overflow/underflow exponents scan safely.
- Confirms malformed/endptr RFC cases such as `123abc`, `.`, `e10`, `1e`, `1e+`, and leading whitespace through the wrapper keep the documented behavior.

Failure tip: inspect the RFC-0001 case list in the test itself, `float/include/proven/float_parse.h`, `float/src/float_parse.c`, and `float/src/decimal_input.c` if a named RFC audit case fails.

### 39. `tests/test_unit_float_format_policy` - float format policy scaffold

Intent: verify the new float format policy seam preserves the current simple formatter behavior and supports shortest-mode requests explicitly.

Sub-checks:

- Confirms the DEFAULT and SIMPLE policies match the current `PROVEN_ARG_F64` formatter output for representative finite values.
- Confirms NaN and infinity spellings stay aligned with the current formatter.
- Confirms `PROVEN_FLOAT_FORMAT_POLICY_RYU` with shortest mode returns a compact shortest-form output.
- Confirms invalid policy and invalid mode values return `PROVEN_ERR_INVALID_ARG`.
- Confirms too-small output buffers return `PROVEN_ERR_OUT_OF_BOUNDS`.
- Confirms the `f32` policy entry point follows the same shortest and fixed-precision behavior.

Failure tip: inspect `float/src/float_format.c`, `float/include/proven/float_format.h`, and `include/proven/float_config.h` if the policy seam or fixed formatter helper regresses.

### 40. `tests/test_unit_float_shortest_known` - float shortest known values

Intent: verify the shortest float formatting policy emits the documented exact spellings for representative f64 and f32 values.

Sub-checks:

- Confirms representative finite f64 values format to the expected shortest strings.
- Confirms representative finite f32 values format to the expected shortest strings through the float32 policy shim.
- Confirms zero, signed zero, integer, power-of-ten, subnormal, and max-finite edge cases keep their documented spellings.

Failure tip: inspect `float/src/float_format.c` if the shortest-policy output drifts or if RYU requests stop reaching the active backend.

### 41. `tests/test_unit_float_shortest_roundtrip` - float shortest round-trip

Intent: verify shortest float formatting round-trips through host strtod for representative f64 and f32 values, including the broader float32 fraction, power-of-two, signed-symmetry, and 0.001 / 0.0001 tie-break samples added during the staged float upgrade.

Sub-checks:
- Representative finite f64 values, including the largest binary64 subnormal shortest literal pair and the existing subnormal boundary cases
- Representative finite f32 values
- Fixed-versus-scientific tie-break cases around 0.001 for both widths

Failure tip: inspect `float/src/float_format.c` if the shortest output stops round-tripping or if the representative corpus drifts.

### 41a. `tests/test_unit_float_shortest_tie_break` - float shortest tie-break corpus

Intent: verify the shortest round-trip corpus keeps the 0.001 and 0.0001 fixed-versus-scientific tie-break cases pinned for both f64 and f32 coverage, along with the next 0.01 and 0.00001 precision-band samples.

Sub-checks:
- `tests/test_unit_float_shortest_roundtrip.c` contains the f64 and f32 `0.001`, `0.0001`, `0.01`, and `0.00001` cases
- `tests/test_differential_float_corpus_f64.c` contains the matching upgrade corpus cases

Failure tip: inspect the shortest corpus tests if the tie-break cases disappear or are renamed.

### 42. `tests/test_stress_job_concurrency` - job queue stress

Intent: verify the hosted job queue tolerates concurrent producers and a close
racing active submitters, drains every accepted job exactly once, and releases
every parked worker.

Sub-checks:

- Launches four producer threads against a small bounded queue.
- Submits 1024 jobs per producer while yielding between retries.
- Counts total executions with an atomic counter.
- Uses per-slot atomics to detect duplicate or missing execution.
- Runs a second phase that closes while four producers are still submitting.
- Joins those producers before destroy, then proves every accepted job ran once
  and no job ran twice.

Failure tip: run `./nob tsan` if available and inspect `src/proven/job.c` plus
`platform/proven_sys_thread.c` if counts drift, a wake is lost, or a producer
stalls.

### 43. `tests/test_differential_float_host_oracle_f64` - float host oracle

Intent: compare representative finite float parsing and simple fixed-format rendering against the platform C library without sharing implementation code, including signed zero and negative boundary cases, plus the 0.001 / 0.0001 fixed-versus-scientific boundary samples.

Sub-checks:

- Parses a representative finite decimal corpus with host `strtod` and with `proven_scan_f64`.
- Compares parsed bit patterns for exact agreement on the finite corpus.
- Formats the same finite values with the default fixed formatter path.
- Chooses the same scientific-versus-fixed branch threshold as the library for the comparison corpus.
- Compares the library text against host `snprintf` on the same finite inputs.

Failure tip: inspect `fmt/src/scan_float.c` and `float/src/float_format.c` if the host oracle and library disagree on the representative finite corpus.

### 43a. `tests/test_differential_float_host_oracle_f32` - float host oracle float32

Intent: compare representative finite float32 fixed-format rendering against the platform C library without sharing implementation code, including the 0.001 / 0.0001 boundary samples.

Sub-checks:

- Formats representative finite float32 values with the default fixed formatter path.
- Chooses the same scientific-versus-fixed branch threshold as the library for the comparison corpus.
- Compares the library text against host `snprintf` on the same finite float32 inputs.
- Confirms the written count matches the host oracle string length.

Failure tip: inspect `float/src/float_format.c` if the float32 host oracle and library disagree on the representative finite corpus.

### 44. `tests/test_differential_float_corpus_f64` - float upgrade corpus

Intent: pin representative exact-range, subnormal-boundary, off-range, and shortest-format float spellings while the long-term parser and formatter upgrade stays staged.

Sub-checks:

- Parses representative boundary spellings around the exact integer range, the binary64 unit-in-the-last-place boundary, the true-min half threshold, the high-end overflow boundary, and the subnormal edge, including negative counterparts where the same exact bits are expected.
- Compares representative scanned values against the host `strtod` bit pattern for the same text.
- Representative exact-range and subnormal-boundary doubles with the shortest policy, including the matching negative special cases and the largest binary64 subnormal shortest pair.
- Confirms the expected shortest spellings for `DBL_MIN`, `DBL_MAX`, `DBL_TRUE_MIN`, and their negative counterparts, plus nearby exact values.
- Confirms the shortest corpus also keeps representative float32 samples pinned for `0.0001f`, `0.2f`, `0.29999998f`, `1.0000002f`, `2.5f`, and `33554432.0f`.

Failure tip: inspect `fmt/src/scan_float.c` and `float/src/float_format.c` if a representative corpus value changes bit pattern or shortest spelling.

### 44a. `tests/test_differential_float_corpus_f32` - float upgrade corpus float32 coverage

Intent: keep the documented float32 shortest literals pinned in the upgrade corpus alongside the existing float64 coverage.

Sub-checks:

- The upgrade-corpus source keeps a dedicated float32 shortest section.
- The documented float32 shortest literals for `FLT_MIN`, `FLT_TRUE_MIN`, and `FLT_MAX` remain present with their signed counterparts.
- The float32 short-literal coverage also pins representative fraction and power-of-two samples such as `0.2f`, `0.29999998f`, `-0.2f`, `-0.29999998f`, `1.0000002f`, `-1.0000002f`, `2.5f`, `-2.5f`, `33554432.0f`, and `-33554432.0f`.
- The float32 short-literal coverage stays aligned with `float_decimal.c` and the float32 shortest-policy path.

Failure tip: inspect `tests/test_differential_float_corpus_f64.c` first. If the source contract fails, restore the missing float32 section before changing the formatter.

### 44b. `tests/test_unit_float_f32_boundaries` - float32 boundary neighbors

Intent: keep the float32 ULP-adjacent neighbors around `FLT_MIN` and `FLT_TRUE_MIN` pinned in both the upgrade corpus and the shortest round-trip corpus so the parser-driven backend preserves the documented boundary spellings.

Sub-checks:

- Confirms `tests/test_differential_float_corpus_f64.c` still records the float32 value one ULP below `FLT_MIN` and the value one ULP above `FLT_TRUE_MIN` with their documented shortest spellings.
- Confirms `tests/test_unit_float_shortest_roundtrip.c` still round-trips those same float32 boundary neighbors through the scanner.
- Keeps the two values distinct from the already-pinned `FLT_MIN` and `FLT_TRUE_MIN` cases.

Failure tip: inspect `tests/test_differential_float_corpus_f64.c` and `tests/test_unit_float_shortest_roundtrip.c` if one of the boundary-neighbor spellings disappears, changes, or stops round-tripping.

### 45. `tests/test_unit_float_exact_range` - float exact-range backend

Intent: verify that the decimal-to-double path stays deterministic without the host strtod fallback and preserves representative exact-range spellings.

Sub-checks:
- Confirms representative exact-range, subnormal-boundary, true-min half-threshold, and high-end boundary spellings still parse to the documented bits.
- Confirms `fmt/src/scan.c` no longer calls host `strtod` for decimal conversion.
- Confirms `float/src/float_format.c` keeps the shortest-format helper routed through the shared direct-dispatch helper path.

Failure tip: inspect `fmt/src/scan_float.c` and the shared float decimal helper if the exact-range backend falls back to host strtod or the corpus drifts.

### 49. `tests/test_unit_float_shortest_scientific_guard` - float shortest scientific guard

Intent: verify the shortest float formatter handles very small finite values by producing a valid shortest candidate instead of an invalid scientific normalization result.

Sub-checks:
- Confirms representative tiny finite values on both signs still format successfully through the shortest policy.
- Confirms the formatted spelling round-trips through the library scanner.
- Confirms the formatted spelling matches the shortest candidate found by exhaustive fixed-precision search over the documented precision range.

Failure tip: inspect `float/src/decimal_input.c` and `float/src/float_format.c` if the shortest formatter rejects a tiny finite value, emits an invalid scientific spelling, or stops matching the shortest exhaustive candidate.

### 51. `tests/test_unit_u8str_borrow` - U8 string borrow (fixed-capacity over caller memory)

Intent: verify `proven_u8str_borrow` and `proven_u8str_reset` over caller-owned memory.

Sub-checks:

- Borrow sets the borrowed flag and starts empty and valid.
- Fixed-capacity append and `append_fmt` work; an over-capacity append fails atomically.
- `append_byte` fills to capacity then returns `PROVEN_ERR_OUT_OF_BOUNDS`.
- A growing call that would reallocate (`append_grow`, `reserve`) is rejected without touching caller memory; a within-capacity grow succeeds.
- `reset` empties the buffer for reuse.
- `destroy` on a borrow frees nothing and clears the handle.

Failure tip: inspect `proven_u8str_borrow`/`proven_u8str_reset` and the `borrowed`-flag guards in `reserve`, `append_grow`, `replace_at_grow`, and `destroy` in `src/proven/u8str.c`.

### 52. `tests/test_unit_mem_copy` - bounded memory copy & move

Intent: verify `proven_mem_copy` performs a bounded byte copy.

Sub-checks:

- Copies a source that fits, including the exact-capacity case.
- Rejects an overflowing source with `PROVEN_ERR_OUT_OF_BOUNDS` and writes nothing.
- Treats a zero-size source as a no-op and rejects a null destination.

Failure tip: inspect `proven_mem_copy` in `src/proven/memory.c`.

## Failure triage workflow

1. Find the first `[PROVEN][TEST][FAIL]` line. Later failures can be cascading noise.
2. Note the `stage` field.
- `link`: inspect the compiler/linker diagnostic immediately above the failure.
- `install`: inspect build-root permissions or stale locked output files.
- `run`: inspect the failing executable's assertion output.
3. Read the `[PROVEN][TEST][INTENT]` and `[PROVEN][TEST][FAIL_HINT]` lines printed before the executable ran.
4. If an assertion failed, read `[PROVEN][CHECK][COND]`, `[PROVEN][CHECK][INTENT]`, and `[PROVEN][CHECK][FAIL_HINT]`.
5. Re-run the narrowest affected command first. For a regression, use `./nob regression`. For a freestanding failure, use `./nob freestanding`. For job/thread failures, use `./nob tsan` when available.
6. After a fix, run at least `./nob build`, plus `strict-error`, sanitizer, freestanding, or cross modes appropriate to the touched area.

## Change policy

When behavior changes:

1. Add or update the narrowest test first.
2. Confirm the new test fails for the expected reason when practical.
3. Implement the change.
4. Make test output explain the intent and failure hint for the changed behavior.
5. Run the narrow test through `nob.c`.
6. Run `./nob build`.
7. Run sanitizer, freestanding, or cross modes when the changed area requires them.
8. Update this file if the test matrix, sub-checks, or failure guidance changes.

## Release validation

Recommended release gate:

```sh
./nob clean -build-root build-out/proven_c_lib
./nob strict-error -build-root build-out/proven_c_lib
./nob regression-asan -build-root build-out/proven_c_lib
./nob regression-ubsan -build-root build-out/proven_c_lib
./nob freestanding -build-root build-out/proven_c_lib
./nob cross -build-root build-out/proven_c_lib
```

Optional compiler-specific gate:

```sh
./nob strict-error -cc clang -build-root build-out/proven_c_lib
```
