/* SPDX-License-Identifier: MIT */
#include "proven.h"
#include <stdio.h>
#include <stdlib.h>
#include <stdbool.h>
#include <string.h>
#include "../platform/proven_sys_random_chunk.h"

static const char *const build_header_manifest[] = {
#undef PROVEN_BUILD_HEADERS_MANIFEST_INCLUDED
#define PROVEN_BUILD_HEADER(path) path,
#include "../build_headers.inc"
#ifndef PROVEN_BUILD_HEADERS_MANIFEST_INCLUDED
#error "build_headers.inc must define PROVEN_BUILD_HEADERS_MANIFEST_INCLUDED"
#endif
#undef PROVEN_BUILD_HEADER
};

static void require_impl(bool cond, const char *cond_text, const char *msg, const char *file, int line) {
    if (!cond) {
        fprintf(stderr, "\n[PROVEN][CHECK][FAIL] file=%s line=%d\n", file, line);
        fprintf(stderr, "[PROVEN][CHECK][COND] %s\n", cond_text);
        fprintf(stderr, "[PROVEN][CHECK][INTENT] %s\n", msg);
        fprintf(stderr, "[PROVEN][CHECK][FAIL_HINT] This source-contract check protects a portability or documentation invariant. Inspect the named file and restore the expected safe pattern.\n");
        exit(1);
    }
}

#define require(cond, msg) require_impl((cond), #cond, (msg), __FILE__, __LINE__)

static char *read_text_file(const char *path) {
    FILE *f = fopen(path, "rb");
    require(f != NULL, path);
    require(fseek(f, 0, SEEK_END) == 0, "seek end");
    long n = ftell(f);
    require(n >= 0, "tell");
    require(fseek(f, 0, SEEK_SET) == 0, "seek set");
    char *buf = (char*)malloc((size_t)n + 1u);
    require(buf != NULL, "malloc");
    size_t got = fread(buf, 1u, (size_t)n, f);
    require(got == (size_t)n, "read full file");
    buf[got] = '\0';
    fclose(f);
    return buf;
}

static bool contains(const char *haystack, const char *needle) {
    return strstr(haystack, needle) != NULL;
}

static bool build_manifest_contains(const char *path) {
    for (size_t i = 0; i < sizeof build_header_manifest / sizeof build_header_manifest[0]; ++i) {
        if (strcmp(build_header_manifest[i], path) == 0) return true;
    }
    return false;
}

static int require_manifest_paths_exist(void) {
    int missing = 0;
    for (size_t i = 0;
         i < sizeof build_header_manifest / sizeof build_header_manifest[0];
         ++i) {
        FILE *f = fopen(build_header_manifest[i], "rb");
        if (!f) {
            fprintf(stderr,
                    "[PROVEN][TEST][INFO] dependency manifest path does not exist: %s\n",
                    build_header_manifest[i]);
            ++missing;
            continue;
        }
        fclose(f);
    }
    return missing;
}

static int require_header_dir_in_manifest(const char *dir_path) {
    proven_allocator_t heap = proven_heap_allocator();
    proven_result_dir_t opened = proven_fs_dir_open(heap, proven_u8str_view_from_cstr(dir_path));
    require(proven_is_ok(opened.err), "open header directory");

    int missing = 0;
    proven_fs_dir_entry_t entry = {0};
    proven_err_t step = PROVEN_OK;
    while (proven_is_ok(step = proven_fs_dir_next(&opened.value, &entry))) {
        proven_size_t len = entry.name.size;
        if (len < 3 || memcmp(entry.name.ptr + len - 2, ".h", 2) != 0) continue;

        char path[512];
        if (len > 255 || snprintf(path, sizeof path, "%s/%.*s", dir_path, (int)len,
                                  (const char *)entry.name.ptr) >= (int)sizeof path) {
            fprintf(stderr, "[PROVEN][TEST][INFO] header path is too long for manifest audit: %s\n",
                    dir_path);
            ++missing;
            continue;
        }
        if (!build_manifest_contains(path)) {
            fprintf(stderr, "[PROVEN][TEST][INFO] header absent from nob.c dependency manifest: %s\n",
                    path);
            ++missing;
        }
    }
    proven_fs_dir_close(&opened.value);
    require(step == PROVEN_ERR_EOF, "finish header directory scan");
    return missing;
}

int main(void) {
    char *fs = read_text_file("fs/platform/proven_sys_fs.c");
    char *fs_win = read_text_file("fs/platform/proven_sys_fs_win.c");
    require(contains(fs_win, "if (!w) return (proven_sys_dir_handle_t){ .internal = NULL };"), "Windows directory open checks the wide path before CreateFileW");
    require(contains(fs_win, "if (!wd)"), "Windows directory open checks win_dir allocation before dereference");
    require(contains(fs_win, "q - 116444736000000000LL"), "Windows FILETIME conversion uses the Unix epoch delta");
    require(contains(fs_win, "if (r < 0) { r += 10000000LL; s -= 1; }"), "Windows FILETIME conversion floors a pre-1970 time, nanoseconds kept positive");
    require(contains(fs, "off_t mmap_offset"), "POSIX mmap stores offset in an off_t temporary");
    require(contains(fs, "(size_t)mmap_offset != offset"), "POSIX mmap rejects size_t to off_t truncation");
    require(contains(fs_win, "FILE_APPEND_DATA"), "Windows append opens with FILE_APPEND_DATA");
    /* Found by the first native Windows run of the full suite (B-035, 2026-09-30). Linux never
     * compiles these branches, so their shape is pinned here. */
    require(contains(fs_win, "success = RemoveDirectoryW(wpath) != 0;"),
            "Windows remove deletes an empty directory, as POSIX remove() does");
    require(contains(fs_win, "err == ERROR_BROKEN_PIPE"),
            "Windows file read maps a closed pipe writer to EOF");
    /* readdir() returns NULL for BOTH "the directory ended" and "the read failed", and
     * only errno tells them apart - so it must be cleared first. A listing cut short by
     * a failing disk or a vanished NFS mount used to look exactly like a complete one,
     * which is how a backup silently skips files. There is no way to provoke a readdir
     * failure from a test on a healthy host, so the contract lives here, in the source. */
    require(contains(fs, "int proven_sys_fs_dir_step") && contains(fs_win, "int proven_sys_fs_dir_step"), "the PAL directory walk can report failure, not just end-of-directory");
    require(contains(fs, "errno = 0;"), "POSIX dir_step clears errno so a NULL readdir can be told apart from a failure");
    require(contains(fs, "return (errno != 0) ? -1 : 0;"), "POSIX dir_step reports a readdir failure as failure");
    require(contains(fs_win, "ERROR_NO_MORE_FILES"), "Windows dir_step tells a finished directory apart from a failed one");
    require(!contains(fs_win, "SetFilePointer(h, 0, NULL, FILE_END)"), "Windows append does not emulate O_APPEND with a one-time seek");
    free(fs_win);
    free(fs);

    char *fs_c = read_text_file("fs/src/fs.c");
    require(contains(fs_c, "proven_sys_fs_dir_step"), "the public directory walk uses the failure-reporting PAL entry point");
    require(!contains(fs_c, "if (!proven_sys_fs_dir_next(dh, &se)) return PROVEN_ERR_EOF;"),
            "a failed directory read is not reported to the caller as end-of-directory");
    free(fs_c);

    char *env = read_text_file("platform/proven_sys_env.c");
    require(!contains(env, "wchar_t wname[256]"), "Windows env key conversion has no 255-byte fixed limit");
    require(contains(env, "MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, name, -1, NULL, 0)"), "Windows env key conversion sizes its buffer first");
    free(env);

    char *sysio = read_text_file("io/src/sysio.c");
    require(!contains(sysio, "char key_buf[256]"), "public env API has no 255-byte fixed key limit");
    require(!contains(sysio, "key.size >= 256"), "public env API does not reject oversized keys before PAL lookup");
    free(sysio);

    /* The PAL used to implement read, write and seek in inline-assembly raw
     * syscalls, one path per architecture. It bought nothing - proven_sys_fs.c in
     * the same library already calls libc's open/read/write - and it cost real
     * things: three of the four paths were unverifiable on a machine without the
     * cross-toolchains, and because the console path issued raw `syscall`
     * instructions, LD_PRELOAD tracing was BLIND to every one of this library's
     * console writes.
     *
     * It is gone. This contract keeps it gone: an architecture-specific syscall
     * path is a thing you add on purpose, not something that creeps back. */
    char *io = read_text_file("platform/proven_sys_io.c");
    require(!contains(io, "__asm__ volatile"), "the PAL uses libc, not hand-written syscall assembly");
    require(contains(io, "lseek("), "seek goes through libc lseek");
    require(contains(io, "fsync("), "durability goes through libc fsync");
    require(contains(io, "GetFileType(h) == FILE_TYPE_DISK"),
            "Windows positioned I/O refuses a pipe or console (POSIX ESPIPE)");
    require(contains(io, "e == ERROR_BROKEN_PIPE"),
            "Windows stream read maps a closed pipe writer to EOF");
    require(contains(io, "(void)SetFilePointerEx(h, saved, NULL, FILE_BEGIN);"),
            "Windows pread/pwrite restore the file position");
    free(io);

    /* PROVEN_ERR_LAST must name the enum's real last code, or a range check written against it
     * (the PROVEN_ERR_RESERVED_END promise) silently stops covering a code added later. */
    {
        char *types = read_text_file("include/proven/types.h");
        const char *end = strstr(types, "} proven_err_t;");
        require(end != NULL, "types.h declares proven_err_t");
        const char *q = end;
        while (q > types && (q[-1] == ' ' || q[-1] == '\n' || q[-1] == ',' || q[-1] == '\r')) --q;
        const char *id_end = q;
        while (q > types && (q[-1] == '_' || (q[-1] >= 'A' && q[-1] <= 'Z') || (q[-1] >= '0' && q[-1] <= '9'))) --q;
        char want[96];
        snprintf(want, sizeof want, "#define PROVEN_ERR_LAST %.*s", (int)(id_end - q), q);
        require(contains(types, want), "PROVEN_ERR_LAST names the last proven_err_t enumerator");
        require(contains(types, "#define PROVEN_ERR_RESERVED_END 0x1000"), "the error-code ceiling is 0x1000, as promised");
        free(types);
    }

    /* RFC-0009 X-004: functions named *_internal / *_impl in a public header exist for macros,
     * are marked MACRO SUPPORT, and are NOT a stable interface. The list is closed: a new one
     * is a decision, so it has to be added here, marked, and said in the CHANGELOG. */
    {
        static const char *const allowed[] = {
            "proven_fmt_fixed_internal", "proven_u8str_fmt_v2_internal", "proven_scan_fmt_v2_internal", "proven_scan_fmt_internal_view",
            "proven_fmt_to_writer_v2_impl", "proven_sysio_scanner_scan_v2_impl", "proven_sysio_print_v2_impl",
            "proven_sysio_scan_chunk_v2_impl", "proven_fmt_to_v2_internal",
        };
        int found = 0;
        for (size_t h = 0; h < sizeof build_header_manifest / sizeof build_header_manifest[0]; ++h) {
            const char *hp = build_header_manifest[h];
            /* public headers only; the alias layer repeats every name by design */
            if (!strstr(hp, "include/") || strstr(hp, "alias_xcv.h")) continue;
            char *text = read_text_file(hp);
            if (!text) continue;
            /* every declaration "<type> proven_..._internal(" or "..._impl(" at line start */
            for (const char *line = text; line && *line; ) {
                const char *eol = strchr(line, '\n');
                size_t len = eol ? (size_t)(eol - line) : strlen(line);
                if (len > 0 && line[0] != ' ' && line[0] != '#' && line[0] != '/' && line[0] != '*') {
                    const char *open = memchr(line, '(', len);
                    if (open) {
                        const char *e = open;
                        while (e > line && (e[-1] == '_' || (e[-1] >= 'a' && e[-1] <= 'z') || (e[-1] >= '0' && e[-1] <= '9'))) --e;
                        size_t nlen = (size_t)(open - e);
                        bool special = (nlen > 9 && memcmp(open - 9, "_internal", 9) == 0) ||
                                       (nlen > 5 && memcmp(open - 5, "_impl", 5) == 0) ||
                                       (nlen > 14 && memcmp(open - 14, "_internal_view", 14) == 0);
                        if (special && nlen > 7 && memcmp(e, "proven_", 7) == 0) {
                            bool listed = false;
                            for (size_t a = 0; a < sizeof allowed / sizeof allowed[0]; ++a) {
                                if (strlen(allowed[a]) == nlen && memcmp(allowed[a], e, nlen) == 0) listed = true;
                            }
                            if (!listed) fprintf(stderr, "unlisted macro-support function: %.*s in %s\n", (int)nlen, e, hp);
                            require(listed, "every *_internal / *_impl function in a public header is on the closed list");
                            /* the MACRO SUPPORT mark sits within the three lines above */
                            const char *back = line;
                            for (int k = 0; k < 4 && back > text; ++k) {
                                back--;
                                while (back > text && back[-1] != '\n') back--;
                            }
                            const char *mark = strstr(back, "MACRO SUPPORT");
                            require(mark != NULL && mark < line, "each one is marked MACRO SUPPORT right above its declaration");
                            ++found;
                        }
                    }
                }
                line = eol ? eol + 1 : NULL;
            }
            free(text);
        }
        require(found == (int)(sizeof allowed / sizeof allowed[0]), "all listed macro-support functions are still declared");
    }

    char *job = read_text_file("src/proven/job.c");
    require(contains(job, "admission_state"), "job system has a single admission state");
    require(contains(job, "proven_job_begin_submit"), "job submit claims admission before queue slot claim");
    require(contains(job, "proven_job_end_submit"), "job submit releases admission after commit");
    require(contains(job, "proven_sys_semaphore_wait"),
            "an idle job worker parks on the thread PAL instead of polling");
    require(contains(job, "proven_sys_semaphore_post"),
            "job publication and close wake parked workers");
    require(!contains(job, "Back-off to prevent 100% CPU starvation"),
            "the idle worker loop no longer repeatedly yields");
    free(job);

    char *thread_h = read_text_file("platform/proven_sys_thread.h");
    require(contains(thread_h, "proven_sys_semaphore_t"),
            "the thread PAL exposes an opaque counting semaphore");
    require(contains(thread_h, "proven_sys_semaphore_init"),
            "the thread PAL can initialize a counting semaphore");
    require(contains(thread_h, "proven_sys_semaphore_wait"),
            "the thread PAL can park on a counting semaphore");
    require(contains(thread_h, "proven_sys_semaphore_post"),
            "the thread PAL can wake a parked waiter");
    require(contains(thread_h, "proven_sys_semaphore_destroy"),
            "the thread PAL can release semaphore resources");
    free(thread_h);

    char *thread_c = read_text_file("platform/proven_sys_thread.c");
    require(contains(thread_c, "CreateSemaphoreW"),
            "the Windows thread PAL uses a kernel semaphore");
    require(contains(thread_c, "WaitForSingleObject"),
            "the Windows semaphore wait blocks in the kernel");
    require(contains(thread_c, "ReleaseSemaphore"),
            "the Windows semaphore post retains wake permits");
    require(contains(thread_c, "pthread_cond_wait"),
            "the POSIX semaphore wait parks on a condition variable");
    require(contains(thread_c, "pthread_cond_signal"),
            "the POSIX semaphore post wakes one waiter");
    free(thread_c);

    char *nob = read_text_file("nob.c");
    require(contains(nob, "Proven_Test_Case"), "nob.c stores structured metadata for each test executable");
    require(contains(nob, "hash_bytes(&current_hash, &objects_hash, sizeof objects_hash);"),
            "a test relinks when a library object's CONTENTS change, not only its whole-second mtime");
    require(contains(nob, "record_build_state(&j->link, j->dep_tmp, j->dep_path, j->hash_path, objects_hash);"),
            "and the recorded link state folds in the same object hash, or every cached build relinks every test");
    require(contains(nob, "\"-jobs\"") && contains(nob, "run_tests_parallel") && contains(nob, "nob__proc_wait_async(r->run_proc, 1)"),
            "-jobs runs tests in their own directories and waits for whichever finishes first (RFC-0009 X-006)");
    require(contains(nob, "reason=not-a-git-checkout"),
            "a build from an unpacked release archive skips the repository checks instead of failing on git");
    require(contains(nob, "[PROVEN][BUILD][KEEP_GOING][SUMMARY]") && contains(nob, "\"-keep-going\""),
            "nob.c can run every test and list the failures instead of stopping at the first (RFC-0009 X-006)");
    require(contains(nob, "nob_cmd_run_opt(&j->link, (Nob_Cmd_Opt){ .async = &one, .dont_reset = true })"),
            "test executables are linked in parallel, then run one at a time in registry order (RFC-0009 P-108)");
    require(contains(nob, "[PROVEN][BUILD][BEGIN]"), "nob.c announces the build mode and output directory before platform-specific setup");
    require(contains(nob, "[PROVEN][BUILD][NOTE]"), "nob.c warns when it detects a Windows or MSYS2 runtime that may need extra PATH/toolchain setup");
    require(contains(nob, "[PROVEN][BUILD][PHASE] library compilation start"), "nob.c prints a build-phase banner before source compilation begins");
    require(contains(nob, "[PROVEN][BUILD][PHASE] test link-and-run start"), "nob.c prints a build-phase banner before linked test executables run");
    require(contains(nob, "[PROVEN][BUILD][PASS]"), "nob.c prints a standard build pass line after all selected tests succeed");
    require(!contains(nob, "mkdir %s >nul"), "nob.c does not use silent cmd.exe mkdir redirection on Windows");
    require(!contains(nob, "mkdir -p %s"), "nob.c does not depend on a POSIX shell for recursive directory creation");
    require(contains(nob, "[PROVEN][TEST][BEGIN]"), "nob.c prints a standard test begin line before execution");
    require(contains(nob, "[PROVEN][TEST][INTENT]"), "nob.c prints each test executable intent before execution");
    require(contains(nob, "[PROVEN][TEST][FAIL_HINT]"), "nob.c prints a failure hint before each test executable runs");
    require(contains(nob, "[PROVEN][TEST][PASS]"), "nob.c prints a standard pass line after each test executable succeeds");

    /* nob.c and this test include the same preprocessed manifest. A commented or
     * disabled entry therefore cannot masquerade as an active dependency. Enumerate
     * the library, PAL, test, and example roots consumed by the build so a new helper
     * cannot silently leave stale objects behind. */
    require(contains(nob, "#include \"build_headers.inc\""),
            "nob.c consumes the shared preprocessed dependency manifest");
    require(contains(nob, "#ifndef PROVEN_BUILD_HEADERS_MANIFEST_INCLUDED"),
            "nob.c fails compilation if the header manifest include is disabled");
    require(contains(nob, "#include \"build_tests.inc\""),
            "nob.c consumes the shared preprocessed test registry");
    require(contains(nob, "#ifndef PROVEN_BUILD_TESTS_MANIFEST_INCLUDED"),
            "nob.c fails compilation if the test manifest include is disabled");
    require(contains(nob, "checked_needs_rebuild"),
            "nob.c checks the tri-state dependency timestamp result");
    require(contains(nob, "hash_paths_contents"),
            "nob.c validates every declared header once per build");
    require(contains(nob, "\"-MMD\", \"-MF\""),
            "objects and tests are built with compiler dependency files");
    require(contains(nob, "depfile_state_hash(&compile, dep_path, &current_hash)"),
            "object cache keys are the exact compile command plus the contents of every file its depfile names");
    require(contains(nob, "depfile_state_hash(&j->link, j->dep_path, &current_hash)"),
            "test cache keys are the exact link command plus the contents of every file its depfile names");
    require(contains(nob, "hash_file_contents(&h, deps.items[i])"),
            "cache keys hash dependency contents, not only coarse timestamps");
    require(contains(nob, "PROVEN_FREESTANDING_CROSS_SMOKE_PATH"),
            "freestanding cross coverage resolves a stable named path");
    require(!contains(nob, "PROVEN_FREESTANDING_CROSS_SMOKE_TEST"),
            "freestanding cross coverage does not depend on a registry index");
    require(contains(nob, "if (status < 0)"),
            "nob.c stops when a source or header timestamp cannot be inspected");
    require(!contains(nob, "bool rebuild = nob_needs_rebuild"),
            "nob.c does not coerce a dependency stat error into a rebuild request");
    require(build_manifest_contains("build_headers.inc"),
            "the shared manifest invalidates cached outputs when the manifest changes");
    require(build_manifest_contains("build_tests.inc"),
            "test registry changes invalidate cached test executables");
    require(contains(nob, "#include \"build_sources.inc\"") && build_manifest_contains("build_sources.inc"),
            "the library source list is the shared manifest build_sources.inc, and a change to it invalidates outputs");
    require(!contains(nob, "strcmp(srcs[i], \"io/src/fs.c\")") && !contains(nob, "strcmp(src, \"io/src/fs.c\")"),
            "no hand-kept list of hosted-only sources is left in nob.c (RFC-0009 X-005: two copies used to disagree silently)");
    require(require_manifest_paths_exist() == 0,
            "every path in the dependency manifest exists");
    int missing_headers = 0;
    static const char *header_dirs[] = {
        "include/proven", "src/proven", "platform", "fs/include/proven", "fs/include", "fs/src", "fs/platform", "crypto/include/proven", "crypto/src", "crypto/platform",
        "codec/include/proven", "codec/src", "codec/platform", "net/include/proven", "net/src", "net/platform", "math/include/proven", "math/include", "math/src", "locale/include/proven", "locale/include", "locale/src", "regex/include/proven", "regex/include", "regex/src", "proc/include/proven", "proc/include", "proc/src", "proc/platform", "db/include/proven", "db/include", "db/src", "tests"
    };
    for (size_t i = 0; i < sizeof header_dirs / sizeof header_dirs[0]; ++i) {
        missing_headers += require_header_dir_in_manifest(header_dirs[i]);
    }
    require(build_manifest_contains("include/proven.h"),
            "the umbrella header is in the dependency manifest");
    require(missing_headers == 0,
            "every header in the build-consumed roots is present in nob.c's dependency manifest");
    free(nob);

    char *test_md = read_text_file("TEST.md");
    require(contains(test_md, "Failure tip"), "TEST.md documents failure tips for test modes and individual tests");
    require(contains(test_md, "Sub-checks"), "TEST.md documents the lower-level checks covered by each test executable");
    require(contains(test_md, "Log format"), "TEST.md documents the standardized test log format");
    free(test_md);

    /* Documentation gates are part of the complete hosted suite and therefore have
     * the same target contract as every other registered test. MSVC has no dirent.h;
     * directory enumeration must go through the library API, whose PAL already has a
     * Win32 implementation. This source-level check is the executable evidence we can
     * keep on hosts where MSVC itself is unavailable. */
    char *catalog = read_text_file("tests/test_docs_test_catalog.c");
    require(!contains(catalog, "#include <dirent.h>"),
            "the catalog gate does not import the POSIX-only dirent API");
    require(contains(catalog, "proven_fs_dir_open"),
            "the catalog gate enumerates tests through the portable filesystem API");
    require(contains(catalog, "proven_fs_dir_next"),
            "the catalog gate uses the portable directory step API");
    require(contains(catalog, "proven_fs_dir_close"),
            "the catalog gate closes the portable directory iterator");
    free(catalog);

    /*
     * RFC-0008 H-005 and H-006 are Windows defects. This workstation has never run a
     * Windows binary, so the strongest evidence available here is: the Windows sources
     * compile for both Windows targets (./nob cross), and they say what they must say.
     * Neither is a runtime result and neither is offered as one.
     */
    char *pal_fs = read_text_file("fs/platform/proven_sys_fs_win.c");
    require(pal_fs != NULL, "fs/platform/proven_sys_fs_win.c must be readable");
    require(!contains(pal_fs, "MoveFileW("),
            "H-005: the Windows rename must not use MoveFileW, which fails when the destination exists - so the second atomic write to any name failed");
    require(contains(pal_fs, "MoveFileExW(wsrc, wdest, MOVEFILE_REPLACE_EXISTING)"),
            "H-005: the Windows rename replaces an existing destination, which is what an atomic whole-file write needs");
    require(!contains(pal_fs, "MOVEFILE_COPY_ALLOWED)") && !contains(pal_fs, "MOVEFILE_COPY_ALLOWED,"),
            "H-005: no cross-volume copy fallback in the call itself - that is not atomic, and a caller asking for an atomic replacement is not asking for it (the name may still appear in the comment that says why)");
    require(!contains(pal_fs, "DeleteFileW(wdest)"),
            "H-005: the destination is not deleted first, which would open an interval in which the name does not exist");
    /* B-033 symlinks, measured wrong on Windows 11 before these (b033-windows-check.c). */
    require(contains(pal_fs, "wchar_t *wtarget = utf8_to_wide_plain(target);"),
            "B-033: a symlink target is converted without GetFullPathNameW, or a relative target is made absolute against the current directory");
    require(contains(pal_fs, "SYMBOLIC_LINK_FLAG_DIRECTORY"),
            "B-033: a link to a directory is created as a directory link, or it cannot be entered");
    free(pal_fs);

    /* The planner is arithmetic and can be checked here for real, at the boundaries the
     * defect lived at, with a reduced artificial limit - no gigabytes allocated and no
     * pointer constructed outside a real object. */
    {
        const size_t L = 64;   /* stands in for ULONG_MAX */
        require(proven_sys_random_chunk(0, L) == 0, "H-006: nothing left to fill asks for nothing");
        require(proven_sys_random_chunk(1, L) == 1, "H-006: a single byte is one call for one byte");
        require(proven_sys_random_chunk(L - 1, L) == L - 1, "H-006: just under the limit is one call");
        require(proven_sys_random_chunk(L, L) == L, "H-006: exactly the limit is one call, not two");
        require(proven_sys_random_chunk(L + 1, L) == L, "H-006: one past the limit asks for the limit, leaving one byte");
        require(proven_sys_random_chunk(2 * L + 1, L) == L, "H-006: a long request starts with a full chunk");

        /* Walk a whole plan and check it covers the buffer exactly: no gap, no overlap. */
        size_t remaining = 2 * L + 1;
        size_t offset = 0;
        int calls = 0;
        while (remaining > 0 && calls < 100) {
            size_t chunk = proven_sys_random_chunk(remaining, L);
            require(chunk > 0, "H-006: a plan that asks for zero bytes would never finish");
            require(chunk <= remaining, "H-006: a chunk never runs past the end of the buffer");
            offset += chunk;
            remaining -= chunk;
            calls++;
        }
        require(remaining == 0, "H-006: the plan terminates");
        require(offset == 2 * L + 1, "H-006: the chunks cover the buffer exactly - no gap and no overlap");
        require(calls == 3, "H-006: 2*limit+1 bytes take three calls");
    }

    char *pal_random = read_text_file("platform/proven_sys_random.c");
    require(pal_random != NULL, "platform/proven_sys_random.c must be readable");
    require(!contains(pal_random, "(ULONG)len"),
            "H-006: the Windows entropy length must not be cast whole to ULONG - above ULONG_MAX that narrows silently, and a short request reported as success leaves untouched bytes to be read as entropy");
    require(contains(pal_random, "proven_sys_random_chunk(remaining"),
            "H-006: the request is planned in chunks the backend can actually accept");
    require(contains(pal_random, "if (s != 0) return false;"),
            "H-006: a failed chunk fails the whole call - never a fallback to a PRNG");
    free(pal_random);

    /* The manual prints a hand build with no -D flags at all: cc -std=c23 -Iinclude, the
     * program, and every .c file under src/proven and platform. Under a strict -std, glibc hides the
     * POSIX declarations the PAL calls (pread, clock_gettime, O_CLOEXEC ...), so that
     * line failed on GCC 14, where an implicit declaration is an error. nob.c passes the
     * feature macros itself, which is why no build here ever noticed. Each PAL source
     * therefore asks for them before its first include, as proven_sys_fs.c always did. */
    {
        static const char *const pal_sources[] = {
            "platform/proven_sys_env.c", "fs/platform/proven_sys_fs.c",
            "platform/proven_sys_io.c", "platform/proven_sys_math.c",
            "platform/proven_sys_mem.c", "platform/proven_sys_random.c",
            "platform/proven_sys_thread.c", "platform/proven_sys_time.c",
        };
        for (size_t i = 0; i < sizeof pal_sources / sizeof pal_sources[0]; ++i) {
            char *src = read_text_file(pal_sources[i]);
            const char *def = strstr(src, "#define _POSIX_C_SOURCE");
            const char *inc = strstr(src, "#include");
            if (def == NULL || inc == NULL || def > inc) {
                fprintf(stderr, "[PROVEN][CHECK][FILE] %s\n", pal_sources[i]);
            }
            require(def != NULL && inc != NULL && def < inc,
                    "every PAL source defines _POSIX_C_SOURCE before its first #include, so the manual's hand build with no -D flags compiles");
            free(src);
        }
    }

    return 0;
}
