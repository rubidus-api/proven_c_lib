/* SPDX-License-Identifier: MIT */
#if defined(__linux__) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE
#endif
#include "proven.h"
#include "proven_test.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#if defined(_WIN32) || defined(_WIN64)
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <fcntl.h>
#include <signal.h>
#include <stdarg.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#if defined(__linux__)
#include <errno.h>
#include <sys/syscall.h>
#endif
#endif

/* RFC-0064: a file with no name, a file's time below a second, processor time. */

static proven_allocator_t g_heap;
static proven_u8str_view_t sv(const char *s) { return (proven_u8str_view_t){ .ptr = (const proven_byte_t *)s, .size = strlen(s) }; }

static long g_live, g_allow = -1;
static proven_result_mem_mut_t c_alloc(void *c, proven_size_t n, proven_size_t a) {
    if (g_allow == 0) return (proven_result_mem_mut_t){ .err = PROVEN_ERR_NOMEM };
    if (g_allow > 0) g_allow--;
    proven_result_mem_mut_t r = g_heap.alloc_fn(c, n, a);
    if (r.err == PROVEN_OK) g_live++;
    return r;
}
static proven_result_mem_mut_t c_realloc(void *c, void *p, proven_size_t o, proven_size_t n, proven_size_t a) {
    if (g_allow == 0) return (proven_result_mem_mut_t){ .err = PROVEN_ERR_NOMEM };
    if (g_allow > 0) g_allow--;
    return g_heap.realloc_fn(c, p, o, n, a);
}
static void c_free(void *c, void *p) { if (p) g_live--; g_heap.free_fn(c, p); }

static proven_size_t entries(proven_u8str_view_t dir) {
    proven_result_array_t l = proven_fs_list(g_heap, dir);
    PROVEN_TEST_ASSERT(l.err == PROVEN_OK, "the directory lists", "");
    const proven_size_t n = l.value.len;
    proven_fs_list_destroy(g_heap, &l.value);
    return n;
}

/* 1: O_TMPFILE is refused, as a file system without it does; 2: so is every name, as taken. */
static int g_refuse;
#if defined(__linux__)
static int g_tmpfile, g_named, g_same;
static char g_path[4096];
int open(const char *path, int flags, ...) {
    va_list ap;
    va_start(ap, flags);
    const int mode = (flags & (O_CREAT | __O_TMPFILE)) ? va_arg(ap, int) : 0;
    va_end(ap);
    if ((flags & O_TMPFILE) == O_TMPFILE) { g_tmpfile++; if (g_refuse) { errno = EOPNOTSUPP; return -1; } }
    else if (flags & O_EXCL) { g_named++; g_same += strcmp(g_path, path) == 0; snprintf(g_path, sizeof g_path, "%s", path); if (g_refuse == 2) { errno = EEXIST; return -1; } }
    return (int)syscall(SYS_openat, AT_FDCWD, path, flags, mode);
}
#endif

static void die(void) {
#if defined(_WIN32) || defined(_WIN64)
    TerminateProcess(GetCurrentProcess(), 7);
#else
    raise(SIGKILL);
#endif
}

static void whole(proven_u8str_view_t d, proven_allocator_t count) {
    proven_result_file_t f = proven_fs_temp_unnamed(count, d);
    PROVEN_TEST_ASSERT(f.err == PROVEN_OK && g_live == 0, "made, and no memory kept", "");
    PROVEN_TEST_ASSERT(proven_fs_write(f.value, proven_mem_view_from_u8(sv("hello"))).value == 5, "written", "");
    PROVEN_TEST_ASSERT(proven_fs_seek(f.value, 0, PROVEN_FS_SEEK_SET).err == PROVEN_OK, "rewound", "");
    proven_byte_t b[8];
    PROVEN_TEST_ASSERT(proven_fs_read(f.value, (proven_mem_mut_t){ .ptr = b, .size = sizeof b }).value == 5 && memcmp(b, "hello", 5) == 0, "and read back", "");
    proven_result_file_t g = proven_fs_temp_unnamed(count, d);
    PROVEN_TEST_ASSERT(g.err == PROVEN_OK && proven_fs_read(g.value, (proven_mem_mut_t){ .ptr = b, .size = sizeof b }).value == 0, "another is another", "");
#if defined(_WIN32) || defined(_WIN64)
    PROVEN_TEST_ASSERT(entries(d) == 2, "here they have names until the close", "");
    proven_result_array_t l = proven_fs_list(g_heap, d);
    PROVEN_TEST_ASSERT(l.err == PROVEN_OK, "listed", "");
    for (proven_size_t i = 0; i < l.value.len; ++i) {
        const proven_fs_entry_t *e = proven_array_get(&l.value, i);
        proven_result_u8str_t p = proven_u8str_create_from_view(g_heap, d);
        PROVEN_TEST_ASSERT(p.err == PROVEN_OK && proven_u8str_append_grow(g_heap, &p.value, sv("/")) == PROVEN_OK && proven_u8str_append_grow(g_heap, &p.value, proven_u8str_as_view(&e->name)) == PROVEN_OK, "its path", "");
        PROVEN_TEST_ASSERT(proven_fs_open(g_heap, proven_u8str_as_view(&p.value), PROVEN_FS_READ).err == PROVEN_ERR_BUSY, "which nobody else can open", "");
        proven_u8str_destroy(g_heap, &p.value);
    }
    proven_fs_list_destroy(g_heap, &l.value);
    DWORD info = 1;
    PROVEN_TEST_ASSERT(GetHandleInformation((HANDLE)f.value.internal.ptr, &info) && (info & HANDLE_FLAG_INHERIT) == 0, "not inherited", "");
#else
    PROVEN_TEST_ASSERT(entries(d) == 0, "it has no name", "");
    struct stat st;
    PROVEN_TEST_ASSERT(fstat(f.value.internal.fd, &st) == 0 && st.st_nlink == 0 && (st.st_mode & 07777) == 0600 && S_ISREG(st.st_mode), "owner-only, and no link to it", "");
    PROVEN_TEST_ASSERT((fcntl(f.value.internal.fd, F_GETFD) & FD_CLOEXEC) != 0, "not inherited", "");
#endif
    PROVEN_TEST_ASSERT(proven_fs_close(f.value) == PROVEN_OK && proven_fs_close(g.value) == PROVEN_OK && entries(d) == 0, "closed: gone", "");
}

int main(int argc, char **argv) {
    g_heap = proven_heap_allocator();
    if (argc == 3 && strcmp(argv[1], "child") == 0) {
        proven_result_file_t f = proven_fs_temp_unnamed(g_heap, sv(argv[2]));
        if (f.err != PROVEN_OK || proven_fs_write(f.value, proven_mem_view_from_u8(sv("left"))).value != 4) return 0;
        die();
        return 0;
    }
    PROVEN_TEST_SUITE("a file with no name, a file's time, processor time", "RFC-0064.", "Inspect proven_fs_temp_unnamed, proven_sys_fs_open_nameless and _vanishing, proven_sys_fs_stat_checked, proven_sys_time_process_ns.");
    proven_allocator_t count = { .ctx = g_heap.ctx, .alloc_fn = c_alloc, .realloc_fn = c_realloc, .free_fn = c_free };
    proven_result_u8str_t usual = proven_fs_temp_dir(g_heap);
    PROVEN_TEST_ASSERT(usual.err == PROVEN_OK, "the usual place", "");
    proven_result_u8str_t made = proven_fs_temp_dir_create(g_heap, proven_u8str_as_view(&usual.value), sv("proven-un-"));
    PROVEN_TEST_ASSERT(made.err == PROVEN_OK, "a directory of our own", "");
    const proven_u8str_view_t d = proven_u8str_as_view(&made.value);

    PROVEN_TEST_SECTION("a file with no name", "Written, read, nobody else's, gone.", "");
    whole(d, count);
#if defined(__linux__)
    PROVEN_TEST_ASSERT(g_tmpfile == 2 && g_named == 0, "O_TMPFILE was asked for, and nothing else", "");
    g_refuse = 1;
    g_named = 0;
    whole(d, count);
    PROVEN_TEST_ASSERT(g_named == 2, "and without it the other way does the same", "");
    g_refuse = 2;
    g_named = 0;
    PROVEN_TEST_ASSERT(proven_fs_temp_unnamed(count, d).err == PROVEN_ERR_EXISTS && g_named == 16 && g_same == 0 && g_live == 0, "sixteen names that are taken, each another", "");
    g_refuse = 0;
#endif
    for (int refuse = 0; refuse < 2; ++refuse) {
        g_refuse = refuse;
        PROVEN_TEST_ASSERT(proven_fs_temp_unnamed(count, sv("")).err == PROVEN_ERR_INVALID_ARG &&
                           proven_fs_temp_unnamed(count, (proven_u8str_view_t){ .ptr = (const proven_byte_t *)"a\0b", .size = 3 }).err == PROVEN_ERR_INVALID_ARG &&
                           proven_fs_temp_unnamed((proven_allocator_t){ 0 }, d).err == PROVEN_ERR_INVALID_ARG, "no directory, one with a NUL, no allocator", "");
        proven_result_u8str_t none = proven_u8str_create_from_view(g_heap, d);
        PROVEN_TEST_ASSERT(none.err == PROVEN_OK && proven_u8str_append_grow(g_heap, &none.value, sv("/none")) == PROVEN_OK, "a name", "");
        PROVEN_TEST_ASSERT(proven_fs_temp_unnamed(count, proven_u8str_as_view(&none.value)).err == PROVEN_ERR_NOT_FOUND, "a directory that is not there", "");
        proven_u8str_destroy(g_heap, &none.value);
        int worked = 0;
        for (g_allow = 0; g_allow < 12 && !worked;) {
            const long had = g_allow;
            proven_result_file_t f = proven_fs_temp_unnamed(count, d);
            if (f.err == PROVEN_OK) { worked = 1; PROVEN_TEST_ASSERT(had > 0 && proven_fs_close(f.value) == PROVEN_OK, "with memory", ""); }
            else PROVEN_TEST_ASSERT(f.err == PROVEN_ERR_NOMEM, "without it", "");
            PROVEN_TEST_ASSERT(g_live == 0 && entries(d) == 0, "nothing kept, nothing left", "");
            g_allow = had + 1;
        }
        g_allow = -1;
        PROVEN_TEST_ASSERT(worked, "and at last it works", "");
#if !defined(_WIN32) && !defined(_WIN64)
        if (geteuid() != 0) {
            char zd[4096];
            snprintf(zd, sizeof zd, "%.*s", (int)d.size, (const char *)d.ptr);
            PROVEN_TEST_ASSERT(chmod(zd, 0500) == 0 && proven_fs_temp_unnamed(count, d).err == PROVEN_ERR_PERMISSION && chmod(zd, 0700) == 0, "a directory one may not write to", "");
        }
#endif
    }
    g_refuse = 0;

    PROVEN_TEST_SECTION("a program that is killed", "Leaves nothing.", "");
    {
        char dir[4096], cmd[9000];
        snprintf(dir, sizeof dir, "%.*s", (int)d.size, (const char *)d.ptr);
#if defined(_WIN32) || defined(_WIN64)
        char self[4096];
        PROVEN_TEST_ASSERT(GetModuleFileNameA(NULL, self, sizeof self) > 0, "this program", "");
        snprintf(cmd, sizeof cmd, "\"\"%s\" child \"%s\"\"", self, dir);
        const int rc = system(cmd);
        PROVEN_TEST_ASSERT(rc == 7, "the child made one and was ended", "");
#else
        (void)cmd;
        const pid_t pid = fork();
        if (pid == 0) { execl(argv[0], argv[0], "child", dir, (char *)NULL); _exit(0); }
        int status = 0;
        PROVEN_TEST_ASSERT(pid > 0 && waitpid(pid, &status, 0) == pid && WIFSIGNALED(status) && WTERMSIG(status) == SIGKILL, "the child made one and was killed", "");
#endif
        PROVEN_TEST_ASSERT(entries(d) == 0, "nothing is left", "");
    }

    PROVEN_TEST_SECTION("a file's time", "Below a second.", "proven_sys_fs_stat_checked.");
    {
        proven_result_u8str_t p = proven_u8str_create_from_view(g_heap, d);
        PROVEN_TEST_ASSERT(p.err == PROVEN_OK && proven_u8str_append_grow(g_heap, &p.value, sv("/f")) == PROVEN_OK, "a name", "");
        const proven_u8str_view_t path = proven_u8str_as_view(&p.value);
        PROVEN_TEST_ASSERT(proven_fs_write_file(g_heap, path, proven_mem_view_from_u8(sv("x"))) == PROVEN_OK, "a file", "");
        proven_fs_stat_t st;
        memset(&st, 0xff, sizeof st);
        PROVEN_TEST_ASSERT(proven_fs_stat(g_heap, path, &st) == PROVEN_OK && st.modified_ns < 1000000000u, "a part of a second", "");
        const proven_time_t now = proven_time_now(), then = st.modified_at * (proven_time_t)1000000000 + st.modified_ns;
        PROVEN_TEST_ASSERT(now - then < (proven_time_t)120 * 1000000000 && then - now < (proven_time_t)10 * 1000000000, "which is about now", "");
        char zp[4096];
        snprintf(zp, sizeof zp, "%.*s", (int)path.size, (const char *)path.ptr);
        static const struct { long long s; unsigned ns; } at[] = { { 1700000000, 123456700 }, { 1700000000, 999999900 }, { 1700000000, 0 }, { 0, 100 }, { -1, 999999900 }, { -1000000, 1000 } };
        for (int i = 0; i < 6; ++i) {
#if defined(_WIN32) || defined(_WIN64)
            const unsigned long long t = (unsigned long long)(116444736000000000LL + at[i].s * 10000000LL) + at[i].ns / 100u;
            const FILETIME ft = { .dwLowDateTime = (DWORD)t, .dwHighDateTime = (DWORD)(t >> 32) };
            const HANDLE h = CreateFileA(zp, FILE_WRITE_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
            const bool set = h != INVALID_HANDLE_VALUE && SetFileTime(h, NULL, NULL, &ft);
            if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
#else
            const struct timespec ts[2] = { { .tv_sec = (time_t)at[i].s, .tv_nsec = (long)at[i].ns }, { .tv_sec = (time_t)at[i].s, .tv_nsec = (long)at[i].ns } };
            const bool set = utimensat(AT_FDCWD, zp, ts, 0) == 0;
            /* What the file system kept, asked of it directly: it may keep no more than it can. */
            struct stat raw;
            PROVEN_TEST_ASSERT(stat(zp, &raw) == 0, "", "");
            if (set && (raw.st_mtime != (time_t)at[i].s
#if !defined(__APPLE__)
                || raw.st_mtim.tv_nsec != (long)at[i].ns
#endif
                )) { PROVEN_TEST_INFO("this file system does not keep time {}", PROVEN_ARG(i)); continue; }
#endif
            PROVEN_TEST_ASSERT(set && proven_fs_stat(g_heap, path, &st) == PROVEN_OK && st.modified_at == at[i].s && st.modified_ns == at[i].ns, "set and read back, before 1970 too", "");
        }
        PROVEN_TEST_ASSERT(proven_fs_remove(g_heap, path) == PROVEN_OK, "removed", "");
        proven_u8str_destroy(g_heap, &p.value);
    }
    PROVEN_TEST_ASSERT(proven_fs_rmdir(g_heap, d) == PROVEN_OK, "the directory is empty", "");
    proven_u8str_destroy(g_heap, &made.value);
    proven_u8str_destroy(g_heap, &usual.value);

    PROVEN_TEST_SECTION("processor time", "Grows with work and not with waiting.", "proven_sys_time_process_ns.");
    {
        const proven_time_t start = proven_time_process_cpu();
        PROVEN_TEST_ASSERT(start >= 0, "the system says", "");
        const proven_time_t tick = (proven_time_t)16 * 1000000;
        volatile unsigned x = 0;
        proven_time_t last = start;
        const proven_time_t began = proven_time_monotonic_now();
        while (last - start < 80 * tick && proven_time_monotonic_now() - began < (proven_time_t)120 * 1000000000) {
            for (int i = 0; i < 100000; ++i) x = x + (unsigned)i;
            const proven_time_t now = proven_time_process_cpu();
            PROVEN_TEST_ASSERT(now >= last, "never goes back", "");
            last = now;
        }
        const proven_time_t took = proven_time_monotonic_now() - began;
        (void)x;
        PROVEN_TEST_ASSERT(last - start >= 80 * tick, "work is counted, past a second", "");
        PROVEN_TEST_ASSERT(last - start <= took + 3 * tick, "one thread's is no more than the time that passed", "");
        const proven_time_t before = proven_time_process_cpu();
        proven_time_sleep(400);
        PROVEN_TEST_ASSERT(proven_time_process_cpu() - before < (proven_time_t)200 * 1000000, "sleep is not", "");
    }

    PROVEN_TEST_PASS("the file is nobody else's and leaves nothing, its time is whole, and work is counted.");
    return 0;
}
