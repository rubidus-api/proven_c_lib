/* SPDX-License-Identifier: MIT */
/*
 * RFC-0080 phase 1 (D-108): child processes. The test runs its own executable as the child
 * (`--child <mode> ...`), so every check needs nothing installed. The pure rules (Windows quoting,
 * the batch refusal, PATH entries, the environment merge) are checked on every system.
 */
#if !defined(_WIN32) && !defined(_WIN64)
#ifndef _DEFAULT_SOURCE
#define _DEFAULT_SOURCE
#endif
#endif
#include "proven.h"
#include "proven_test.h"
#include "../proc/src/proc_internal.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(_WIN32) || defined(_WIN64)
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <fcntl.h>
#include <io.h>
#include <direct.h>
#define PT_WIN 1
#else
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <sys/stat.h>
#if defined(__linux__)
#include <sys/syscall.h>
#endif
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#define PT_WIN 0
#endif

static proven_allocator_t g_heap;
static char g_self[4096];
static char g_dir[4096];   /* an absolute scratch folder */

// -----------------------------------------------------------------------------
// The child
// -----------------------------------------------------------------------------

static void pt_sleep_ms(unsigned ms) {
#if PT_WIN
    Sleep(ms);
#else
    struct timespec ts = { (time_t)(ms / 1000), (long)(ms % 1000) * 1000000L };
    while (nanosleep(&ts, &ts) != 0 && errno == EINTR) {}
#endif
}

static void pt_out(FILE *f, const char *s, size_t n) {
    fwrite(s, 1, n, f);
    fflush(f);
}

#if PT_WIN
/* The arguments as CommandLineToArgvW reads the line, in UTF-8 (the narrow argv is the ANSI
 * code page's). */
static char **pt_wide_args(int *count) {
    typedef LPWSTR *(WINAPI * split_fn)(LPCWSTR, int *);
    HMODULE sh = LoadLibraryW(L"shell32.dll");
    split_fn split = sh ? (split_fn)(void (*)(void))GetProcAddress(sh, "CommandLineToArgvW") : NULL;
    if (!split) return NULL;
    LPWSTR *w = split(GetCommandLineW(), count);
    if (!w) return NULL;
    char **a = calloc((size_t)*count + 1, sizeof(char *));
    for (int i = 0; i < *count; ++i) {
        const int n = WideCharToMultiByte(CP_UTF8, 0, w[i], -1, NULL, 0, NULL, NULL);
        a[i] = malloc((size_t)n);
        WideCharToMultiByte(CP_UTF8, 0, w[i], -1, a[i], n, NULL, NULL);
    }
    LocalFree(w);
    return a;
}
#endif

static int child_main(int argc, char **argv) {
#if PT_WIN
    _setmode(_fileno(stdout), _O_BINARY);
    _setmode(_fileno(stderr), _O_BINARY);
    _setmode(_fileno(stdin), _O_BINARY);
#endif
    const char *mode = argv[2];
    if (!strcmp(mode, "echo")) {
        /* Each argument after the mode, then '\n'. */
#if PT_WIN
        int wc = 0;
        char **wa = pt_wide_args(&wc);
        if (!wa) return 90;
        for (int i = 3; i < wc; ++i) { pt_out(stdout, wa[i], strlen(wa[i])); pt_out(stdout, "\n", 1); }
#else
        for (int i = 3; i < argc; ++i) { pt_out(stdout, argv[i], strlen(argv[i])); pt_out(stdout, "\n", 1); }
#endif
        return 0;
    }
    if (!strcmp(mode, "exit")) return atoi(argv[3]);
    if (!strcmp(mode, "sleep")) { pt_sleep_ms((unsigned)atoi(argv[3])); return 0; }
    if (!strcmp(mode, "flood")) {
        /* n bytes to each stream, in turns of 1000, so both pipes fill. */
        long n = atol(argv[3]);
        static char block[1000];
        memset(block, 'o', sizeof block);
        static char eblock[1000];
        memset(eblock, 'e', sizeof eblock);
        for (long done = 0; done < n; done += 1000) {
            const size_t k = (size_t)(n - done < 1000 ? n - done : 1000);
            fwrite(block, 1, k, stdout);
            fwrite(eblock, 1, k, stderr);
        }
        fflush(stdout);
        fflush(stderr);
        return 3;
    }
    if (!strcmp(mode, "cat")) {
        char b[4096];
        size_t k;
        while ((k = fread(b, 1, sizeof b, stdin)) > 0) pt_out(stdout, b, k);
        return 0;
    }
    if (!strcmp(mode, "both")) { pt_out(stdout, "o1\n", 3); pt_out(stderr, "e1\n", 3); pt_out(stdout, "o2\n", 3); return 0; }
    if (!strcmp(mode, "lines")) { pt_out(stderr, "a\nb\r\n\nc", 7); return 0; }
    if (!strcmp(mode, "env")) {
        for (int i = 3; i < argc; ++i) {
            const char *v = getenv(argv[i]);
            if (!v) v = "<unset>";
            pt_out(stdout, v, strlen(v));
            pt_out(stdout, "\n", 1);
        }
        return 0;
    }
    if (!strcmp(mode, "cwd")) {
#if PT_WIN
        wchar_t w[4096];
        char u[8192];
        GetCurrentDirectoryW(4096, w);
        const int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, u, sizeof u, NULL, NULL);
        pt_out(stdout, u, n > 0 ? (size_t)n - 1 : 0);
#else
        char b[4096];
        if (getcwd(b, sizeof b)) pt_out(stdout, b, strlen(b));
#endif
        return 0;
    }
    if (!strcmp(mode, "fds")) {
#if PT_WIN
        /* argv[3]: a handle value this process must not hold as the parent's event. */
        HANDLE h = (HANDLE)(uintptr_t)strtoull(argv[3], NULL, 10);
        const bool held = SetEvent(h) != 0;
        pt_out(stdout, held ? "held" : "none", 4);
#else
        int open_fds = 0;
        for (int fd = 3; fd < 1024; ++fd) if (fcntl(fd, F_GETFD) != -1) ++open_fds;
        char b[32];
        const int n = snprintf(b, sizeof b, "%d", open_fds);
        pt_out(stdout, b, (size_t)n);
#endif
        return 0;
    }
    if (!strcmp(mode, "grandchild") || !strcmp(mode, "orphan")) {
        /* Start a sleeping grandchild in this process's own group or job; "orphan" lets it hold
         * our stdout and exits at once. */
        const char *ga[] = { g_self, "--child", "sleep", "20000", NULL };
        proven_proc_spec_t s = { .argv = ga };
        if (!strcmp(mode, "orphan")) s.out = PROVEN_PROC_STDIO_INHERIT;
        proven_proc_t *g;
        if (proven_proc_spawn(proven_heap_allocator(), &s, &g) != PROVEN_OK) return 91;
        char b[32];
        const int n = snprintf(b, sizeof b, "%lld\n", (long long)proven_proc_id(g));
        pt_out(stdout, b, (size_t)n);
        if (!strcmp(mode, "orphan")) _Exit(0);
        pt_sleep_ms(20000);
        return 0;
    }
#if !PT_WIN
    if (!strcmp(mode, "signal")) { raise(SIGTERM); return 0; }
#endif
    return 99;
}

// -----------------------------------------------------------------------------
// Helpers
// -----------------------------------------------------------------------------

static proven_u8str_view_t pt_v(const char *s) { return (proven_u8str_view_t){ (const proven_byte_t *)s, strlen(s) }; }

static bool pt_eq(proven_u8str_t s, const char *want) {
    const proven_u8str_view_t v = proven_u8str_as_view(&s);
    return v.size == strlen(want) && memcmp(v.ptr, want, v.size) == 0;
}

static void pt_join(char *dst, size_t cap, const char *dir, const char *name) {
    snprintf(dst, cap, "%s%s%s", dir, PT_WIN ? "\\" : "/", name);
}

/* Run `mode` with its arguments (NULL-terminated, at most 16). */
static proven_err_t pt_run(const char *const *args, const proven_proc_spec_t *base, const proven_proc_run_opts_t *opts,
                           proven_proc_run_result_t *res) {
    const char *argv[24] = { g_self, "--child" };
    int n = 2;
    for (int i = 0; args[i] && n < 22; ++i) argv[n++] = args[i];
    argv[n] = NULL;
    proven_proc_spec_t s = base ? *base : (proven_proc_spec_t){ 0 };
    s.argv = argv;
    proven_proc_run_opts_t o = opts ? *opts : (proven_proc_run_opts_t){ 0 };
    if (!o.out_cap) o.out_cap = 1 << 22;
    if (!o.err_cap) o.err_cap = 1 << 22;
    return proven_proc_run(g_heap, &s, &o, res);
}

static bool pt_process_gone(long long pid, unsigned within_ms) {
    for (unsigned waited = 0; waited <= within_ms; waited += 50) {
#if PT_WIN
        HANDLE h = OpenProcess(SYNCHRONIZE, FALSE, (DWORD)pid);
        if (!h) return true;
        const DWORD w = WaitForSingleObject(h, 0);
        CloseHandle(h);
        if (w == WAIT_OBJECT_0) return true;
#else
        char path[64], b[512];
        snprintf(path, sizeof path, "/proc/%lld/stat", pid);
        FILE *f = fopen(path, "r");
        if (f) {
            /* A zombie is gone for this purpose: it runs nothing (a container's PID 1 may not reap). */
            const size_t k = fread(b, 1, sizeof b - 1, f);
            fclose(f);
            b[k] = 0;
            const char *paren = strrchr(b, ')');
            if (paren && paren[1] == ' ' && paren[2] == 'Z') return true;
        } else if (kill((pid_t)pid, 0) != 0 && errno == ESRCH) {
            return true;
        }
#endif
        pt_sleep_ms(50);
    }
    return false;
}

static int g_lines_n;
static char g_lines[8][16];
static void pt_line(void *ctx, proven_u8str_view_t line) {
    (void)ctx;
    if (g_lines_n < 8) {
        snprintf(g_lines[g_lines_n], sizeof g_lines[0], "%.*s", (int)line.size, (const char *)line.ptr);
        ++g_lines_n;
    }
}

static proven_time_t g_stop_at;
static bool pt_stop(void *ctx) {
    (void)ctx;
    return proven_time_monotonic_now() >= g_stop_at;
}

// -----------------------------------------------------------------------------
// Sections
// -----------------------------------------------------------------------------

static void test_pure(void) {
    PROVEN_TEST_SECTION("the pure rules", "Windows quoting, the batch rule, PATH entries, the environment merge.",
                        "Inspect proc/src/proc.c, the first part.");
    struct { const char *const argv[4]; const char *line; } q[] = {
        { { "prog", "a", NULL }, "prog a" },
        { { "C:\\Program Files\\x.exe", "a b", NULL }, "\"C:\\Program Files\\x.exe\" \"a b\"" },
        { { "p", "", NULL }, "p \"\"" },
        { { "p", "a\"b", NULL }, "p \"a\\\"b\"" },
        { { "p", "a\\b", NULL }, "p a\\b" },
        { { "p", "a b\\", NULL }, "p \"a b\\\\\"" },
        { { "p", "a\\\\\"b", NULL }, "p \"a\\\\\\\\\\\"b\"" },
        { { "p", "\t", "x\ny" }, "p \"\t\" \"x\ny\"" },
    };
    for (size_t i = 0; i < sizeof q / sizeof q[0]; ++i) {
        char *line;
        proven_size_t sz;
        PROVEN_TEST_ASSERT(proven_proc_internal_win_line(g_heap, q[i].argv, &line, &sz) == PROVEN_OK, "a line is built", "");
        if (strcmp(line, q[i].line) != 0) PROVEN_TEST_INFO("case {}: {}", PROVEN_ARG((int)i), PROVEN_ARG((const char *)line));
        PROVEN_TEST_ASSERT(strcmp(line, q[i].line) == 0, "the line is the C runtime's quoting", "");
        g_heap.free_fn(g_heap.ctx, line);
    }
    {
        const char *const bad[] = { "a\"b", "x", NULL };
        char *line;
        proven_size_t sz;
        PROVEN_TEST_ASSERT(proven_proc_internal_win_line(g_heap, bad, &line, &sz) == PROVEN_ERR_INVALID_ARG, "a quote in the program is refused", "");
        static char big[40000];
        memset(big, 'x', sizeof big - 1);
        const char *const longer[] = { "p", big, NULL };
        PROVEN_TEST_ASSERT(proven_proc_internal_win_line(g_heap, longer, &line, &sz) == PROVEN_ERR_INVALID_ARG, "a line over 32,766 units is refused", "");
        big[32760] = 0;
        PROVEN_TEST_ASSERT(proven_proc_internal_win_line(g_heap, longer, &line, &sz) == PROVEN_OK, "a line under it is built", "");
        g_heap.free_fn(g_heap.ctx, line);
        PROVEN_TEST_ASSERT(proven_proc_internal_utf16_units("a\xC3\xA9\xE2\x82\xAC\xF0\x9F\x98\x80", 10) == 5, "UTF-16 units counted", "");
    }
    const char *batch[] = { "x.bat", "C:\\d\\X.CMD", "x.cmd.", "x.bat ", "x.cMd. . ", "a/b.Bat" };
    for (size_t i = 0; i < sizeof batch / sizeof batch[0]; ++i)
        PROVEN_TEST_ASSERT(proven_proc_internal_is_batch(batch[i], strlen(batch[i])), "a batch name, trailing dots and spaces too", "");
    const char *notbatch[] = { "x.exe", "bat", "x.batx", "x.cm", ".cmdx", "cmd" };
    for (size_t i = 0; i < sizeof notbatch / sizeof notbatch[0]; ++i)
        PROVEN_TEST_ASSERT(!proven_proc_internal_is_batch(notbatch[i], strlen(notbatch[i])), "not a batch name", "");
    {
        const char *cur = ":.:/usr/bin::bin:/bin/";
        const char *e;
        proven_size_t n;
        PROVEN_TEST_ASSERT(proven_proc_internal_path_next(&cur, false, &e, &n) && n == 8 && !memcmp(e, "/usr/bin", 8), "POSIX: empty and '.' skipped", "");
        PROVEN_TEST_ASSERT(proven_proc_internal_path_next(&cur, false, &e, &n) && n == 5 && !memcmp(e, "/bin/", 5), "POSIX: relative skipped", "");
        PROVEN_TEST_ASSERT(!proven_proc_internal_path_next(&cur, false, &e, &n), "POSIX: the end", "");
        cur = ";.;C:\\W;\"C:\\Program Files\\x\";rel;\\\\srv\\s;D:x";
        PROVEN_TEST_ASSERT(proven_proc_internal_path_next(&cur, true, &e, &n) && n == 4 && !memcmp(e, "C:\\W", 4), "Windows: a drive path", "");
        PROVEN_TEST_ASSERT(proven_proc_internal_path_next(&cur, true, &e, &n) && n == 18 && !memcmp(e, "C:\\Program Files\\x", 18), "Windows: quotes stripped", "");
        PROVEN_TEST_ASSERT(proven_proc_internal_path_next(&cur, true, &e, &n) && n == 7 && !memcmp(e, "\\\\srv\\s", 7), "Windows: UNC kept, relative skipped", "");
        PROVEN_TEST_ASSERT(!proven_proc_internal_path_next(&cur, true, &e, &n), "Windows: drive-relative D:x skipped", "");
        PROVEN_TEST_ASSERT(!proven_proc_internal_has_separator("tool", true) && proven_proc_internal_has_separator("C:tool", true) &&
                           proven_proc_internal_has_separator("a\\b", true) && !proven_proc_internal_has_separator("a\\b", false),
                           "separators", "");
    }
    {
        const char *base[] = { "=C:=C:\\d", "Path=C:\\W", "HOME=/h", "KEEP=1", "DROP=2" };
        const char *set[] = { "PATH=/p", "NEW=3", "NEW=4", NULL };
        const char *unset[] = { "DROP", NULL };
        const char **l;
        proven_size_t n, sz;
        PROVEN_TEST_ASSERT(proven_proc_internal_env_merge(g_heap, base, 5, set, unset, false, true, &l, &n, &sz) == PROVEN_OK, "Windows merge", "");
        PROVEN_TEST_ASSERT(n == 5 && !strcmp(l[0], "=C:=C:\\d") && !strcmp(l[1], "HOME=/h") && !strcmp(l[2], "KEEP=1") &&
                           !strcmp(l[3], "PATH=/p") && !strcmp(l[4], "NEW=4") && l[5] == NULL,
                           "Windows: Path replaced by PATH, =C: kept, unset gone, the last NEW wins", "");
        PROVEN_TEST_ASSERT(!strcmp(proven_proc_internal_env_find(l, n, "path", true), "/p"), "Windows: found with case ignored", "");
        g_heap.free_fn(g_heap.ctx, (void *)l);
        PROVEN_TEST_ASSERT(proven_proc_internal_env_merge(g_heap, base, 5, set, unset, false, false, &l, &n, &sz) == PROVEN_OK, "POSIX merge", "");
        PROVEN_TEST_ASSERT(n == 6 && !strcmp(l[1], "Path=C:\\W") && !strcmp(l[4], "PATH=/p"), "POSIX: Path and PATH are two names", "");
        PROVEN_TEST_ASSERT(proven_proc_internal_env_find(l, n, "path", false) == NULL, "POSIX: case counts", "");
        g_heap.free_fn(g_heap.ctx, (void *)l);
        PROVEN_TEST_ASSERT(proven_proc_internal_env_merge(g_heap, base, 5, set, NULL, true, false, &l, &n, &sz) == PROVEN_OK && n == 2,
                           "clear: only what is set", "");
        g_heap.free_fn(g_heap.ctx, (void *)l);
        const char *bad1[] = { "NOEQUALS", NULL }, *bad2[] = { "=x", NULL };
        PROVEN_TEST_ASSERT(proven_proc_internal_env_merge(g_heap, base, 5, bad1, NULL, false, false, &l, &n, &sz) == PROVEN_ERR_INVALID_ARG &&
                           proven_proc_internal_env_merge(g_heap, base, 5, bad2, NULL, false, false, &l, &n, &sz) == PROVEN_ERR_INVALID_ARG,
                           "an entry with no name or no '=' is refused", "");
    }
}

static void test_args_and_status(void) {
    PROVEN_TEST_SECTION("arguments and status", "argv arrives as given; exit codes and signals.", "Inspect the command line (Windows) or posix_spawn's argv.");
    const char *args[] = { "echo", "plain", "with space", "", "quote\"in", "back\\slash", "tail\\", "both \\\" mixed\\\\",
                           "\xED\x95\x9C\xEA\xB8\x80 \xF0\x9F\x98\x80", "tab\there", NULL };
    proven_proc_run_result_t r;
    PROVEN_TEST_ASSERT(pt_run(args, NULL, NULL, &r) == PROVEN_OK, "echo runs", "");
    PROVEN_TEST_ASSERT(pt_eq(r.out, "plain\nwith space\n\nquote\"in\nback\\slash\ntail\\\nboth \\\" mixed\\\\\n\xED\x95\x9C\xEA\xB8\x80 \xF0\x9F\x98\x80\ntab\there\n"),
                       "every argument arrives byte for byte", "On Windows: the quoting of proven_proc_internal_win_line.");
    PROVEN_TEST_ASSERT(r.status.how == PROVEN_PROC_EXITED && r.status.code == 0 && !r.timed_out && !r.stopped, "exit 0", "");
    proven_proc_run_result_destroy(g_heap, &r);

    const char *ex[] = { "exit", "7", NULL };
    PROVEN_TEST_ASSERT(pt_run(ex, NULL, NULL, &r) == PROVEN_OK && r.status.how == PROVEN_PROC_EXITED && r.status.code == 7, "exit 7", "");
    proven_proc_run_result_destroy(g_heap, &r);
#if !PT_WIN
    const char *sg[] = { "signal", NULL };
    PROVEN_TEST_ASSERT(pt_run(sg, NULL, NULL, &r) == PROVEN_OK && r.status.how == PROVEN_PROC_SIGNALED && r.status.code == SIGTERM,
                       "a signal is told apart from an exit code", "");
    proven_proc_run_result_destroy(g_heap, &r);
#endif
}

static void test_streams(void) {
    PROVEN_TEST_SECTION("both streams, input, caps, lines", "No deadlock with both pipes full; stdin round trip; caps; stderr lines; MERGE_OUT.",
                        "Inspect proven_sys_proc_read and proven_proc_run.");
    proven_proc_run_result_t r;
    const char *fl[] = { "flood", "1000000", NULL };
    PROVEN_TEST_ASSERT(pt_run(fl, NULL, NULL, &r) == PROVEN_OK, "flood runs", "");
    PROVEN_TEST_ASSERT(proven_u8str_as_view(&r.out).size == 1000000 && proven_u8str_as_view(&r.err).size == 1000000 && r.status.code == 3,
                       "1 MB on each stream at once, all of it", "A deadlock here hangs; a short count drops bytes.");
    proven_proc_run_result_destroy(g_heap, &r);

    proven_proc_run_opts_t caps = { .out_cap = 1000, .err_cap = 10 };
    PROVEN_TEST_ASSERT(pt_run(fl, NULL, &caps, &r) == PROVEN_OK, "flood with caps", "");
    PROVEN_TEST_ASSERT(proven_u8str_as_view(&r.out).size == 1000 && r.out_cut && proven_u8str_as_view(&r.err).size == 10 && r.err_cut &&
                       r.status.code == 3, "the caps keep that much, the rest dropped, the child not blocked", "");
    proven_proc_run_result_destroy(g_heap, &r);

    static proven_byte_t in[300000];
    for (size_t i = 0; i < sizeof in; ++i) in[i] = (proven_byte_t)(i * 7 + 3);
    proven_proc_run_opts_t io = { .in = { in, sizeof in } };
    const char *cat[] = { "cat", NULL };
    PROVEN_TEST_ASSERT(pt_run(cat, NULL, &io, &r) == PROVEN_OK, "cat runs", "");
    PROVEN_TEST_ASSERT(proven_u8str_as_view(&r.out).size == sizeof in && !memcmp(proven_u8str_as_view(&r.out).ptr, in, sizeof in),
                       "300 KB in comes back out: writing and reading interleave", "");
    proven_proc_run_result_destroy(g_heap, &r);

    g_lines_n = 0;
    proven_proc_run_opts_t lo = { .on_err_line = pt_line };
    const char *ln[] = { "lines", NULL };
    PROVEN_TEST_ASSERT(pt_run(ln, NULL, &lo, &r) == PROVEN_OK, "lines runs", "");
    PROVEN_TEST_ASSERT(g_lines_n == 4 && !strcmp(g_lines[0], "a") && !strcmp(g_lines[1], "b") && !strcmp(g_lines[2], "") && !strcmp(g_lines[3], "c"),
                       "stderr lines without \\n or \\r\\n, the empty one and the unterminated last", "");
    proven_proc_run_result_destroy(g_heap, &r);

    const char *both[] = { "both", NULL };
    proven_proc_spec_t merge = { .err = PROVEN_PROC_STDIO_MERGE_OUT };
    PROVEN_TEST_ASSERT(pt_run(both, &merge, NULL, &r) == PROVEN_OK, "both runs", "");
    PROVEN_TEST_ASSERT(pt_eq(r.out, "o1\ne1\no2\n") && proven_u8str_as_view(&r.err).size == 0, "MERGE_OUT: one stream, in order", "");
    proven_proc_run_result_destroy(g_heap, &r);
}

static void test_primitives(void) {
    PROVEN_TEST_SECTION("the primitives", "spawn, read with deadlines, wait repeated, write to a gone child, kill, close.", "Inspect proc/platform.");
    const char *sl[] = { g_self, "--child", "sleep", "20000", NULL };
    proven_proc_t *p;
    proven_proc_spec_t s = { .argv = sl, .in = PROVEN_PROC_STDIO_PIPE, .out = PROVEN_PROC_STDIO_PIPE };
    PROVEN_TEST_ASSERT(proven_proc_spawn(g_heap, &s, &p) == PROVEN_OK && proven_proc_id(p) > 0, "spawn", "");
    proven_byte_t b[16];
    proven_size_t on = 9, en = 9;
    const proven_time_t t0 = proven_time_monotonic_now();
    PROVEN_TEST_ASSERT(proven_proc_read(p, (proven_mem_mut_t){ b, sizeof b }, &on, (proven_mem_mut_t){ 0 }, &en, proven_proc_deadline_in(100)) ==
                       PROVEN_ERR_TIMEOUT && on == 0 && en == 0, "nothing printed: TIMEOUT", "");
    PROVEN_TEST_ASSERT(proven_time_monotonic_now() - t0 >= 90 * 1000000LL, "after the deadline, not before", "");
    proven_proc_status_t st;
    PROVEN_TEST_ASSERT(proven_proc_wait(p, PROVEN_PROC_DONT_WAIT, &st) == PROVEN_ERR_TIMEOUT, "still running", "");
    PROVEN_TEST_ASSERT(proven_proc_kill_tree(p) == PROVEN_ERR_UNSUPPORTED, "kill_tree without NEW_GROUP", "");
    PROVEN_TEST_ASSERT(proven_proc_kill(p) == PROVEN_OK, "kill", "");
    PROVEN_TEST_ASSERT(proven_proc_wait(p, proven_proc_deadline_in(5000), &st) == PROVEN_OK, "the kill ends it", "");
#if PT_WIN
    PROVEN_TEST_ASSERT(st.how == PROVEN_PROC_EXITED && st.code == 1, "TerminateProcess with code 1", "");
#else
    PROVEN_TEST_ASSERT(st.how == PROVEN_PROC_SIGNALED && st.code == SIGKILL, "SIGKILL", "");
#endif
    proven_proc_status_t again;
    PROVEN_TEST_ASSERT(proven_proc_wait(p, PROVEN_PROC_DONT_WAIT, &again) == PROVEN_OK && again.how == st.how && again.code == st.code,
                       "a second wait gives the same status", "");
    PROVEN_TEST_ASSERT(proven_proc_kill(p) == PROVEN_OK, "kill after the end", "");
    static proven_byte_t big[1 << 20];
    proven_size_t w = 0;
    PROVEN_TEST_ASSERT(proven_proc_write_in(p, (proven_mem_view_t){ big, sizeof big }, proven_proc_deadline_in(5000), &w) == PROVEN_ERR_EOF,
                       "writing to a gone child is EOF, and this process is not killed by SIGPIPE", "");
    PROVEN_TEST_ASSERT(proven_proc_read(p, (proven_mem_mut_t){ b, sizeof b }, &on, (proven_mem_mut_t){ 0 }, &en, proven_proc_deadline_in(5000)) == PROVEN_OK,
                       "the end of stdout is something happening", "");
    PROVEN_TEST_ASSERT(proven_proc_read(p, (proven_mem_mut_t){ b, sizeof b }, &on, (proven_mem_mut_t){ 0 }, &en, proven_proc_deadline_in(5000)) == PROVEN_ERR_EOF,
                       "then EOF", "");
    PROVEN_TEST_ASSERT(proven_proc_close_in(p) == PROVEN_OK && proven_proc_close_in(p) == PROVEN_OK, "close_in twice", "");
    PROVEN_TEST_ASSERT(proven_proc_write_in(p, (proven_mem_view_t){ big, 1 }, PROVEN_PROC_DONT_WAIT, &w) == PROVEN_ERR_INVALID_STATE, "write after close_in", "");
    const long long pid = proven_proc_id(p);
    proven_proc_close(p);
#if !PT_WIN
    int ws;
    PROVEN_TEST_ASSERT(waitpid((pid_t)pid, &ws, WNOHANG) < 0 && errno == ECHILD, "close reaped it", "");
#else
    (void)pid;
#endif

    /* close of a running child kills and reaps it. */
    proven_proc_spec_t s2 = { .argv = sl };
    PROVEN_TEST_ASSERT(proven_proc_spawn(g_heap, &s2, &p) == PROVEN_OK, "spawn again", "");
    const long long pid2 = proven_proc_id(p);
    const proven_time_t t1 = proven_time_monotonic_now();
    proven_proc_close(p);
    PROVEN_TEST_ASSERT(proven_time_monotonic_now() - t1 < 5000 * 1000000LL && pt_process_gone(pid2, 3000), "close ends a running child", "");

    /* Errors. */
    const char *missing[] = { "proven-no-such-program-here", NULL };
    proven_proc_spec_t m = { .argv = missing };
    PROVEN_TEST_ASSERT(proven_proc_spawn(g_heap, &m, &p) == PROVEN_ERR_NOT_FOUND, "not on PATH", "");
    char abs_missing[4200];
    pt_join(abs_missing, sizeof abs_missing, g_dir, "nothing-here");
    const char *am[] = { abs_missing, NULL };
    m.argv = am;
    PROVEN_TEST_ASSERT(proven_proc_spawn(g_heap, &m, &p) == PROVEN_ERR_NOT_FOUND, "no such file", "");
    const char *none[] = { NULL };
    m.argv = none;
    PROVEN_TEST_ASSERT(proven_proc_spawn(g_heap, &m, &p) == PROVEN_ERR_INVALID_ARG, "no program", "");
    const char *badtext[] = { g_self, "\xFF", NULL };
    m.argv = badtext;
    PROVEN_TEST_ASSERT(proven_proc_spawn(g_heap, &m, &p) == PROVEN_ERR_INVALID_ARG, "malformed UTF-8", "");
    m.argv = sl;
    m.out = PROVEN_PROC_STDIO_MERGE_OUT;
    PROVEN_TEST_ASSERT(proven_proc_spawn(g_heap, &m, &p) == PROVEN_ERR_INVALID_ARG, "MERGE_OUT for stdout", "");
#if !PT_WIN
    char noexec[4200];
    pt_join(noexec, sizeof noexec, g_dir, "not-executable");
    PROVEN_TEST_ASSERT(proven_fs_write_file(g_heap, pt_v(noexec), (proven_mem_view_t){ (const proven_byte_t *)"x", 1 }) == PROVEN_OK &&
                       proven_fs_chmod(g_heap, pt_v(noexec), PROVEN_FS_PERM_DEFAULT) == PROVEN_OK, "a plain file, no execute bit", "");
    const char *ne[] = { noexec, NULL };
    proven_proc_spec_t n2 = { .argv = ne };
    PROVEN_TEST_ASSERT(proven_proc_spawn(g_heap, &n2, &p) == PROVEN_ERR_PERMISSION, "not executable", "");
#endif
}

#if defined(__linux__)
static void pt_pid_line(void *ctx, proven_u8str_view_t line) {
    long long v = 0;
    for (proven_size_t i = 0; i < line.size && line.ptr[i] >= '0' && line.ptr[i] <= '9'; ++i) v = v * 10 + (line.ptr[i] - '0');
    if (v > 0) *(long long *)ctx = v;
}
/* A child this process may not kill (a set-uid program that changed its user), played by refusing kill. */
static bool g_no_kill;
int kill(pid_t pid, int sig) {
    if (g_no_kill) { errno = EPERM; return -1; }
    return (int)syscall(SYS_kill, pid, sig);
}

static void test_not_ours_to_kill(void) {
    PROVEN_TEST_SECTION("a child that may not be killed", "It is waited for 2 s and left: run answers TIMEOUT, close returns.",
                        "Inspect proven_sys_proc_settle in proc/platform/proven_sys_proc.c.");
    const char *sl[] = { "/bin/sh", "-c", "echo $$ >&2; exec sleep 60", NULL };
    proven_proc_spec_t s = { .argv = sl, .err = PROVEN_PROC_STDIO_PIPE };
    long long pid = 0;
    proven_proc_run_result_t r;
    const proven_proc_run_opts_t o = { .until = proven_proc_deadline_in(500), .err_cap = 100, .on_err_line = pt_pid_line, .line_ctx = &pid };
    int status;
    g_no_kill = true;
    proven_time_t t0 = proven_time_monotonic_now();
    proven_err_t e = proven_proc_run(g_heap, &s, &o, &r);
    proven_time_t took = proven_time_monotonic_now() - t0;
    g_no_kill = false;
    PROVEN_TEST_ASSERT(pid > 0 && kill((pid_t)pid, SIGKILL) == 0 && waitpid((pid_t)pid, &status, 0) == (pid_t)pid, "it was left running", "");
    PROVEN_TEST_ASSERT(e == PROVEN_ERR_TIMEOUT && took >= 2000 * 1000000LL && took < 20000 * 1000000LL, "run gives it up, once", "");

    const char *q[] = { "/bin/sleep", "60", NULL };
    proven_proc_spec_t s2 = { .argv = q };
    proven_proc_t *p;
    PROVEN_TEST_ASSERT(proven_proc_spawn(g_heap, &s2, &p) == PROVEN_OK, "spawn", "");
    const pid_t id = (pid_t)proven_proc_id(p);
    g_no_kill = true;
    t0 = proven_time_monotonic_now();
    proven_proc_close(p);
    took = proven_time_monotonic_now() - t0;
    g_no_kill = false;
    PROVEN_TEST_ASSERT(kill(id, SIGKILL) == 0 && waitpid(id, &status, 0) == id, "close leaves it running", "");
    PROVEN_TEST_ASSERT(took < 20000 * 1000000LL, "and returns", "");
}
#endif

static void test_deadline_stop_tree(void) {
    PROVEN_TEST_SECTION("deadline, stop, the tree", "run's deadline and stop kill the tree; kill_tree reaches a grandchild; pipes held after the exit.",
                        "Inspect proven_proc_run and proven_sys_proc_kill.");
    proven_proc_run_result_t r;
    const char *sl[] = { "sleep", "20000", NULL };
    proven_proc_run_opts_t o = { .until = proven_proc_deadline_in(300) };
    proven_time_t t0 = proven_time_monotonic_now();
    PROVEN_TEST_ASSERT(pt_run(sl, NULL, &o, &r) == PROVEN_OK && r.timed_out && !r.stopped, "the deadline ends it", "");
    PROVEN_TEST_ASSERT(proven_time_monotonic_now() - t0 < 5000 * 1000000LL, "soon after the deadline", "");
    proven_proc_run_result_destroy(g_heap, &r);

    g_stop_at = proven_time_monotonic_now() + 200 * 1000000LL;
    proven_proc_run_opts_t so = { .stop = pt_stop };
    t0 = proven_time_monotonic_now();
    PROVEN_TEST_ASSERT(pt_run(sl, NULL, &so, &r) == PROVEN_OK && r.stopped && !r.timed_out, "stop ends it", "");
    PROVEN_TEST_ASSERT(proven_time_monotonic_now() - t0 < 5000 * 1000000LL, "soon after stop", "");
    proven_proc_run_result_destroy(g_heap, &r);

    /* kill_tree reaches a grandchild. */
    const char *gc[] = { g_self, "--child", "grandchild", NULL };
    proven_proc_spec_t s = { .argv = gc, .out = PROVEN_PROC_STDIO_PIPE, .flags = PROVEN_PROC_NEW_GROUP };
    proven_proc_t *p;
    PROVEN_TEST_ASSERT(proven_proc_spawn(g_heap, &s, &p) == PROVEN_OK, "spawn with NEW_GROUP", "");
    char line[64] = { 0 };
    size_t have = 0;
    while (have < sizeof line - 1 && !memchr(line, '\n', have)) {
        proven_size_t on = 0, en = 0;
        const proven_err_t e = proven_proc_read(p, (proven_mem_mut_t){ (proven_byte_t *)line + have, sizeof line - 1 - have }, &on,
                                                (proven_mem_mut_t){ 0 }, &en, proven_proc_deadline_in(10000));
        if (e != PROVEN_OK) break;
        have += on;
    }
    const long long gpid = atoll(line);
    PROVEN_TEST_ASSERT(gpid > 0, "the grandchild's id is read", "");
    PROVEN_TEST_ASSERT(!pt_process_gone(gpid, 0), "the grandchild runs", "");
    PROVEN_TEST_ASSERT(proven_proc_kill_tree(p) == PROVEN_OK, "kill_tree", "");
    proven_proc_status_t st;
    PROVEN_TEST_ASSERT(proven_proc_wait(p, proven_proc_deadline_in(5000), &st) == PROVEN_OK, "the child ended", "");
    PROVEN_TEST_ASSERT(pt_process_gone(gpid, 3000), "and the grandchild with it", "");
    proven_proc_close(p);

    /* The child exits at once; its grandchild holds stdout: run reads 2 s more, then kills the tree. */
    const char *orphan[] = { "orphan", NULL };
    t0 = proven_time_monotonic_now();
    PROVEN_TEST_ASSERT(pt_run(orphan, NULL, NULL, &r) == PROVEN_OK, "orphan runs", "");
    const proven_time_t took = proven_time_monotonic_now() - t0;
    PROVEN_TEST_ASSERT(r.status.how == PROVEN_PROC_EXITED && r.status.code == 0 && !r.timed_out, "the child's own exit", "");
    PROVEN_TEST_ASSERT(took >= 1500 * 1000000LL && took < 8000 * 1000000LL, "about 2 s after the exit, not forever", "");
    const long long opid = atoll((const char *)proven_u8str_as_view(&r.out).ptr);
    PROVEN_TEST_ASSERT(opid > 0 && pt_process_gone(opid, 3000), "the grandchild holding the pipe is killed", "");
    proven_proc_run_result_destroy(g_heap, &r);
}

static void test_env_cwd_path(void) {
    PROVEN_TEST_SECTION("environment, folder, PATH", "env set/unset/clear; cwd; a program in the current folder is not found; batch files refused.",
                        "Inspect pp_resolve and proven_proc_internal_env_merge in proc/src/proc.c.");
    proven_proc_run_result_t r;
    const char *set[] = { "PROVEN_PROC_T=yes", NULL };
    const char *unset[] = { "PROVEN_PROC_U", NULL };
#if PT_WIN
    SetEnvironmentVariableW(L"PROVEN_PROC_U", L"there");
    _putenv("PROVEN_PROC_U=there");
#else
    setenv("PROVEN_PROC_U", "there", 1);
#endif
    const char *env[] = { "env", "PROVEN_PROC_T", "PROVEN_PROC_U", NULL };
    proven_proc_spec_t es = { .env_set = set, .env_unset = unset };
    PROVEN_TEST_ASSERT(pt_run(env, &es, NULL, &r) == PROVEN_OK && pt_eq(r.out, "yes\n<unset>\n"), "set and unset", "");
    proven_proc_run_result_destroy(g_heap, &r);
    PROVEN_TEST_ASSERT(pt_run(env, NULL, NULL, &r) == PROVEN_OK && pt_eq(r.out, "<unset>\nthere\n"), "inherited unchanged", "");
    proven_proc_run_result_destroy(g_heap, &r);

    const char *cwd[] = { "cwd", NULL };
    proven_proc_spec_t cs = { .cwd = g_dir };
    PROVEN_TEST_ASSERT(pt_run(cwd, &cs, NULL, &r) == PROVEN_OK, "cwd runs", "");
    const proven_u8str_view_t got = proven_u8str_as_view(&r.out);
#if PT_WIN
    PROVEN_TEST_ASSERT(got.size == strlen(g_dir) && _strnicmp((const char *)got.ptr, g_dir, got.size) == 0, "the child starts in cwd", "");
#else
    char real[4096];
    PROVEN_TEST_ASSERT(realpath(g_dir, real) && got.size == strlen(real) && !memcmp(got.ptr, real, got.size), "the child starts in cwd", "");
#endif
    proven_proc_run_result_destroy(g_heap, &r);

    /* A copy of this program in the scratch folder: found by its absolute folder on PATH, never
     * as the current folder (nor by '.' or an empty entry on PATH). */
    char planted[4200];
    pt_join(planted, sizeof planted, g_dir, PT_WIN ? "proven-planted.exe" : "proven-planted");
    PROVEN_TEST_ASSERT(proven_fs_copy_file(g_heap, pt_v(g_self), pt_v(planted), NULL) == PROVEN_OK, "the copy", "");
    char path_abs[4300], path_rel[64];
    snprintf(path_abs, sizeof path_abs, "PATH=%s", g_dir);
    snprintf(path_rel, sizeof path_rel, PT_WIN ? "PATH=.;;sub" : "PATH=.::sub");
    const char *by_abs[] = { path_abs, NULL }, *by_rel[] = { path_rel, NULL };
    const char *pa[] = { "proven-planted", "--child", "exit", "5", NULL };
    proven_proc_spec_t ps = { .argv = pa, .env_set = by_abs };
    proven_proc_run_opts_t none = { 0 };
    PROVEN_TEST_ASSERT(proven_proc_run(g_heap, &ps, &none, &r) == PROVEN_OK && r.status.code == 5, "found on an absolute PATH entry", "");
    proven_proc_run_result_destroy(g_heap, &r);
    char here[4096];
#if PT_WIN
    PROVEN_TEST_ASSERT(_getcwd(here, sizeof here) && _chdir(g_dir) == 0, "into the scratch folder", "");
#else
    PROVEN_TEST_ASSERT(getcwd(here, sizeof here) && chdir(g_dir) == 0, "into the scratch folder", "");
#endif
    ps.env_set = by_rel;
    const proven_err_t rel = proven_proc_run(g_heap, &ps, &none, &r);
    ps.env_set = NULL;
    const proven_err_t cur = proven_proc_run(g_heap, &ps, &none, &r);
#if PT_WIN
    (void)_chdir(here);
#else
    (void)!chdir(here);
#endif
    PROVEN_TEST_ASSERT(rel == PROVEN_ERR_NOT_FOUND, "'.', empty and relative PATH entries are not searched", "");
    PROVEN_TEST_ASSERT(cur == PROVEN_ERR_NOT_FOUND, "the current folder is not searched", "");

    /* A relative program with a separator is taken against cwd. */
    const char *rp[] = { PT_WIN ? ".\\proven-planted.exe" : "./proven-planted", "--child", "exit", "6", NULL };
    proven_proc_spec_t rs = { .argv = rp, .cwd = g_dir };
    PROVEN_TEST_ASSERT(proven_proc_run(g_heap, &rs, &none, &r) == PROVEN_OK && r.status.code == 6, "./program against cwd", "");
    proven_proc_run_result_destroy(g_heap, &r);

#if PT_WIN
    char cmdf[4200];
    pt_join(cmdf, sizeof cmdf, g_dir, "proven-batch.cmd");
    PROVEN_TEST_ASSERT(proven_fs_write_file(g_heap, pt_v(cmdf), (proven_mem_view_t){ (const proven_byte_t *)"@exit 0\r\n", 9 }) == PROVEN_OK, "a .cmd", "");
    char forms[3][4300];
    snprintf(forms[0], sizeof forms[0], "%s", cmdf);
    snprintf(forms[1], sizeof forms[1], "%s.", cmdf);
    snprintf(forms[2], sizeof forms[2], "%s\\PROVEN-BATCH.CMD ", g_dir);
    proven_proc_t *p;
    for (int i = 0; i < 3; ++i) {
        const char *ba[] = { forms[i], NULL };
        proven_proc_spec_t bs = { .argv = ba };
        PROVEN_TEST_ASSERT(proven_proc_spawn(g_heap, &bs, &p) == PROVEN_ERR_INVALID_ARG, "a batch file is refused, trailing dot or space too", "");
    }
    const char *byname[] = { "proven-batch", NULL };
    proven_proc_spec_t bn = { .argv = byname, .env_set = by_abs };
    PROVEN_TEST_ASSERT(proven_proc_spawn(g_heap, &bn, &p) == PROVEN_ERR_INVALID_ARG, "a batch file found through PATHEXT is refused", "");
    /* Through cmd.exe, named as the program, it runs. */
    char line[4400];
    snprintf(line, sizeof line, "cmd.exe /d /c \"\"%s\"\"", cmdf);
    const char *ca[] = { "cmd.exe", NULL };
    proven_proc_spec_t cmd = { .argv = ca, .flags = PROVEN_PROC_WIN_RAW_LINE, .win_command_line = line };
    PROVEN_TEST_ASSERT(proven_proc_run(g_heap, &cmd, &none, &r) == PROVEN_OK && r.status.code == 0, "cmd.exe /c runs it", "");
    proven_proc_run_result_destroy(g_heap, &r);
#endif
}

static void test_no_leaks(void) {
    PROVEN_TEST_SECTION("nothing inherited but the three", "A descriptor or handle this process left inheritable does not reach the child.",
                        "POSIX: posix_spawn_file_actions_addclosefrom_np; Windows: PROC_THREAD_ATTRIBUTE_HANDLE_LIST.");
    proven_proc_run_result_t r;
#if PT_WIN
    SECURITY_ATTRIBUTES sa = { sizeof sa, NULL, TRUE };
    HANDLE ev = CreateEventW(&sa, TRUE, FALSE, NULL);
    PROVEN_TEST_ASSERT(ev != NULL, "an inheritable event", "");
    char v[32];
    snprintf(v, sizeof v, "%llu", (unsigned long long)(uintptr_t)ev);
    const char *fd[] = { "fds", v, NULL };
    PROVEN_TEST_ASSERT(pt_run(fd, NULL, NULL, &r) == PROVEN_OK, "fds runs", "");
    PROVEN_TEST_ASSERT(WaitForSingleObject(ev, 0) == WAIT_TIMEOUT, "the child could not set our inheritable event", "");
    CloseHandle(ev);
#else
    const int leak = open("/dev/null", O_RDONLY);   /* no O_CLOEXEC, on purpose */
    PROVEN_TEST_ASSERT(leak >= 0, "a descriptor without close-on-exec", "");
    const char *fd[] = { "fds", NULL };
    PROVEN_TEST_ASSERT(pt_run(fd, NULL, NULL, &r) == PROVEN_OK, "fds runs", "");
#if defined(__GLIBC__) && (__GLIBC__ > 2 || (__GLIBC__ == 2 && __GLIBC_MINOR__ >= 34))
    PROVEN_TEST_ASSERT(pt_eq(r.out, "0"), "the child holds no descriptor above 2", "");
#else
    PROVEN_TEST_INFO("no closefrom file action here: only close-on-exec protects (child saw {})", PROVEN_ARG((const char *)proven_u8str_as_view(&r.out).ptr));
#endif
    close(leak);
#endif
    proven_proc_run_result_destroy(g_heap, &r);

#if !PT_WIN
    /* The status is lost when SIGCHLD is ignored: INVALID_STATE, and no signal to a reused id. */
    struct sigaction ign = { 0 }, old;
    ign.sa_handler = SIG_IGN;
    sigaction(SIGCHLD, &ign, &old);
    const char *ex[] = { g_self, "--child", "exit", "0", NULL };
    proven_proc_spec_t s = { .argv = ex };
    proven_proc_t *p;
    PROVEN_TEST_ASSERT(proven_proc_spawn(g_heap, &s, &p) == PROVEN_OK, "spawn with SIGCHLD ignored", "");
    proven_proc_status_t st;
    proven_err_t e = PROVEN_ERR_TIMEOUT;
    for (int i = 0; i < 100 && e == PROVEN_ERR_TIMEOUT; ++i) e = proven_proc_wait(p, proven_proc_deadline_in(50), &st);
    PROVEN_TEST_ASSERT(e == PROVEN_ERR_INVALID_STATE, "the lost status is INVALID_STATE", "");
    PROVEN_TEST_ASSERT(proven_proc_kill(p) == PROVEN_ERR_INVALID_STATE, "and no kill is sent", "");
    proven_proc_close(p);
    /* run, with no deadline and no stop: it must end, not spin on a wait that cannot succeed. */
    const char *ex2[] = { "exit", "0", NULL };
    const proven_time_t t0 = proven_time_monotonic_now();
    PROVEN_TEST_ASSERT(pt_run(ex2, NULL, NULL, &r) == PROVEN_ERR_INVALID_STATE, "run reports the lost status", "");
    PROVEN_TEST_ASSERT(proven_time_monotonic_now() - t0 < 5000 * 1000000LL, "promptly", "");
    sigaction(SIGCHLD, &old, NULL);
#endif
}

static bool pt_find_self(const char *argv0) {
#if PT_WIN
    (void)argv0;
    wchar_t w[2048];
    const DWORD n = GetModuleFileNameW(NULL, w, 2048);
    if (n == 0 || n >= 2048) return false;
    return WideCharToMultiByte(CP_UTF8, 0, w, -1, g_self, sizeof g_self, NULL, NULL) > 0;
#else
    const ssize_t n = readlink("/proc/self/exe", g_self, sizeof g_self - 1);
    if (n > 0) { g_self[n] = 0; return true; }
    return realpath(argv0, g_self) != NULL;
#endif
}

int main(int argc, char **argv) {
    if (argc >= 3 && !strcmp(argv[1], "--child")) {
        pt_find_self(argv[0]);
        return child_main(argc, argv);
    }
    PROVEN_TEST_SUITE("child processes (RFC-0080)",
        "Start this test's own program as the child: arguments, status, both streams at once, input, caps, lines, deadlines, stop, the tree, the environment, the folder, the PATH rule, batch files, and no inherited handles.",
        "A hang is a deadlock between the pipes; a failure names its section.");
    g_heap = proven_heap_allocator();
    PROVEN_TEST_ASSERT(pt_find_self(argv[0]), "this program's absolute path", "");
    char cwd[4096];
#if PT_WIN
    PROVEN_TEST_ASSERT(_getcwd(cwd, sizeof cwd) != NULL, "the folder", "");
#else
    PROVEN_TEST_ASSERT(getcwd(cwd, sizeof cwd) != NULL, "the folder", "");
#endif
    pt_join(g_dir, sizeof g_dir, cwd, "test_unit_proc.d");
    (void)proven_fs_remove_tree(g_heap, pt_v(g_dir), NULL);
    PROVEN_TEST_ASSERT(proven_fs_mkdir_all(g_heap, pt_v(g_dir)) == PROVEN_OK, "the scratch folder", "");

    test_pure();
    test_args_and_status();
    test_streams();
    test_primitives();
    test_deadline_stop_tree();
#if defined(__linux__)
    test_not_ours_to_kill();
#endif
    test_env_cwd_path();
    test_no_leaks();

    (void)proven_fs_remove_tree(g_heap, pt_v(g_dir), NULL);
    PROVEN_TEST_PASS("child processes: spawned, fed, read, waited for and ended as RFC-0080 says.");
    return 0;
}
