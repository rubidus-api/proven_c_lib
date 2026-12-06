/* SPDX-License-Identifier: MIT */
#include "proven.h"
#include "proven_test.h"
#include <stdio.h>
#include <string.h>

/* RFC-0062: temporary files and directories. */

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
    proven_result_mem_mut_t r = g_heap.realloc_fn(c, p, o, n, a);
    if (r.err == PROVEN_OK && !p) g_live++;
    return r;
}
static void c_free(void *c, void *p) { if (p) g_live--; g_heap.free_fn(c, p); }

static proven_size_t entries(proven_u8str_view_t dir) {
    proven_result_array_t l = proven_fs_list(g_heap, dir);
    PROVEN_TEST_ASSERT(l.err == PROVEN_OK, "the directory lists", "");
    const proven_size_t n = l.value.len;
    proven_fs_list_destroy(g_heap, &l.value);
    return n;
}

int main(void) {
    PROVEN_TEST_SUITE("temporary files", "RFC-0062: names, modes, the three ways out, refusals, and nothing left behind.", "Inspect the last section of src/proven/fs.c, and proven_sys_fs_temp_dir and _mkdir_private.");
    g_heap = proven_heap_allocator();
    proven_allocator_t count = { .ctx = g_heap.ctx, .alloc_fn = c_alloc, .realloc_fn = c_realloc, .free_fn = c_free };

    PROVEN_TEST_SECTION("a directory of our own", "proven_fs_temp_dir and proven_fs_temp_dir_create.", "");
    proven_result_u8str_t usual = proven_fs_temp_dir(g_heap);
    PROVEN_TEST_ASSERT(usual.err == PROVEN_OK && proven_fs_is_absolute(proven_u8str_as_view(&usual.value)), "the usual place is absolute", "");
    proven_result_u8str_t made = proven_fs_temp_dir_create(g_heap, proven_u8str_as_view(&usual.value), sv("proven-test-"));
    PROVEN_TEST_ASSERT(made.err == PROVEN_OK, "a directory in it", "Is the usual place there and writable?");
    const proven_u8str_view_t dir = proven_u8str_as_view(&made.value);
    proven_fs_stat_t st;
    PROVEN_TEST_ASSERT(proven_fs_stat(g_heap, dir, &st) == PROVEN_OK && st.type == PROVEN_FS_TYPE_DIR, "it is one", "");
#if !defined(_WIN32) && !defined(_WIN64)
    PROVEN_TEST_ASSERT((st.perms & 0777u) == 0700u, "owner-only", "proven_sys_fs_mkdir_private");
#endif

    PROVEN_TEST_SECTION("a file", "Create, write, read back, and each way out.", "proven_fs_temp_create, _discard, _keep, _forget.");
    {
        proven_result_fs_temp_t t = proven_fs_temp_create(count, dir, sv("a-"));
        PROVEN_TEST_ASSERT(t.err == PROVEN_OK && t.value.open && entries(dir) == 1, "made", "");
        const proven_u8str_view_t path = proven_u8str_as_view(&t.value.path);
        PROVEN_TEST_ASSERT(path.size == dir.size + 1 + 2 + 13 && memcmp(path.ptr, dir.ptr, dir.size) == 0 && memcmp(path.ptr + dir.size + 1, "a-", 2) == 0 && !proven_fs_is_staging_name(path), "dir, prefix, 13 characters", "");
        PROVEN_TEST_ASSERT(proven_fs_stat(g_heap, path, &st) == PROVEN_OK && st.type == PROVEN_FS_TYPE_FILE && st.size == 0, "an empty file", "");
#if !defined(_WIN32) && !defined(_WIN64)
        PROVEN_TEST_ASSERT((st.perms & 0777u) == 0600u, "owner-only", "PROVEN_SYS_FS_PRIVATE");
#endif
        const proven_result_size_t w = proven_fs_write(t.value.file, proven_mem_view_from_u8(sv("hello")));
        PROVEN_TEST_ASSERT(w.err == PROVEN_OK && w.value == 5 && proven_fs_seek(t.value.file, 0, PROVEN_FS_SEEK_SET).err == PROVEN_OK, "written", "");
        proven_byte_t b[8];
        const proven_result_size_t r = proven_fs_read(t.value.file, (proven_mem_mut_t){ .ptr = b, .size = sizeof b });
        PROVEN_TEST_ASSERT(r.err == PROVEN_OK && r.value == 5 && memcmp(b, "hello", 5) == 0, "and read through the same file", "");
#if !defined(_WIN32) && !defined(_WIN64)
        const proven_file_t was = t.value.file;
#endif
        PROVEN_TEST_ASSERT(proven_fs_temp_discard(count, &t.value) == PROVEN_OK && entries(dir) == 0 && g_live == 0 && !t.value.open, "discarded: no file, no memory", "");
#if !defined(_WIN32) && !defined(_WIN64)
        PROVEN_TEST_ASSERT(proven_fs_write(was, proven_mem_view_from_u8(sv("x"))).err != PROVEN_OK, "and the file is closed", "");
#endif
        PROVEN_TEST_ASSERT(proven_fs_temp_discard(count, &t.value) == PROVEN_OK && proven_fs_temp_keep(&t.value) == PROVEN_ERR_INVALID_STATE, "again: nothing to do; nothing to keep", "");

        t = proven_fs_temp_create(count, dir, (proven_u8str_view_t){ 0 });
        PROVEN_TEST_ASSERT(t.err == PROVEN_OK && proven_fs_temp_keep(&t.value) == PROVEN_OK && !t.value.open && entries(dir) == 1 && proven_fs_temp_keep(&t.value) == PROVEN_ERR_INVALID_STATE, "kept, with no prefix", "");
        PROVEN_TEST_ASSERT(proven_fs_temp_discard(count, &t.value) == PROVEN_OK && entries(dir) == 0 && g_live == 0, "and discarded after all", "");

        t = proven_fs_temp_create(count, dir, sv("r"));
        PROVEN_TEST_ASSERT(t.err == PROVEN_OK && proven_fs_temp_keep(&t.value) == PROVEN_OK, "kept", "");
        proven_result_u8str_t target = proven_u8str_create_from_view(g_heap, dir);
        PROVEN_TEST_ASSERT(target.err == PROVEN_OK && proven_u8str_append_grow(g_heap, &target.value, sv("/final")) == PROVEN_OK, "a name", "");
        PROVEN_TEST_ASSERT(proven_fs_rename(g_heap, proven_u8str_as_view(&t.value.path), proven_u8str_as_view(&target.value)) == PROVEN_OK, "renamed into place", "");
        proven_fs_temp_forget(count, &t.value);
        PROVEN_TEST_ASSERT(g_live == 0 && entries(dir) == 1 && proven_fs_remove(g_heap, proven_u8str_as_view(&target.value)) == PROVEN_OK, "forgotten: the file stays, the memory does not", "");
        proven_u8str_destroy(g_heap, &target.value);

        t = proven_fs_temp_create(count, dir, sv("gone"));
        PROVEN_TEST_ASSERT(t.err == PROVEN_OK && proven_fs_remove(g_heap, proven_u8str_as_view(&t.value.path)) == PROVEN_OK, "removed by somebody", "");
        PROVEN_TEST_ASSERT(proven_fs_temp_discard(count, &t.value) == PROVEN_ERR_NOT_FOUND && g_live == 0 && !t.value.open, "discard says so, and has done the rest", "");
        t = proven_fs_temp_create(count, dir, sv("open"));
        PROVEN_TEST_ASSERT(t.err == PROVEN_OK, "another", "");
        proven_result_u8str_t p = proven_u8str_create_from_view(g_heap, proven_u8str_as_view(&t.value.path));
#if !defined(_WIN32) && !defined(_WIN64)
        const proven_file_t left = t.value.file;
#endif
        proven_fs_temp_forget(count, &t.value);
        PROVEN_TEST_ASSERT(g_live == 0 && proven_fs_remove(g_heap, proven_u8str_as_view(&p.value)) == PROVEN_OK, "an open one forgotten: no memory, and it can be removed", "");
#if !defined(_WIN32) && !defined(_WIN64)
        PROVEN_TEST_ASSERT(proven_fs_write(left, proven_mem_view_from_u8(sv("x"))).err != PROVEN_OK, "and it was closed", "");
#endif
        proven_u8str_destroy(g_heap, &p.value);
    }

    PROVEN_TEST_SECTION("names", "Two thousand, no two alike.", "internal_temp_name.");
    {
        enum { N = 2000 };
        static char names[N][14];
        int same = 0, odd = 0;
        for (int i = 0; i < N; ++i) {
            proven_result_fs_temp_t t = proven_fs_temp_create(g_heap, dir, sv(""));
            PROVEN_TEST_ASSERT(t.err == PROVEN_OK, "one", "");
            const proven_u8str_view_t v = proven_u8str_as_view(&t.value.path);
            memcpy(names[i], v.ptr + v.size - 13, 13);
            for (int k = 0; k < 13; ++k) odd += !((names[i][k] >= '0' && names[i][k] <= '9') || (names[i][k] >= 'a' && names[i][k] <= 'v'));
            for (int k = 0; k < i; ++k) same += memcmp(names[k], names[i], 13) == 0;
            PROVEN_TEST_ASSERT(proven_fs_temp_discard(g_heap, &t.value) == PROVEN_OK, "gone", "");
        }
        PROVEN_TEST_ASSERT(same == 0 && odd == 0 && entries(dir) == 0, "all different, of 0-9a-v", "");
    }

    PROVEN_TEST_SECTION("refusals", "Arguments, directories, memory: an error, no file, no memory kept.", "internal_temp_path and internal_temp_prefix_ok.");
    {
        char longest[244];
        memset(longest, 'x', sizeof longest);
        const proven_u8str_view_t max = { .ptr = (const proven_byte_t *)longest, .size = 242 }, over = { .ptr = (const proven_byte_t *)longest, .size = 243 };
        proven_result_fs_temp_t t = proven_fs_temp_create(count, dir, over);
        PROVEN_TEST_ASSERT(t.err == PROVEN_ERR_INVALID_ARG, "a prefix of 243", "");
#if !defined(_WIN32) && !defined(_WIN64)
        t = proven_fs_temp_create(count, dir, max);
        PROVEN_TEST_ASSERT(t.err == PROVEN_OK && proven_fs_temp_discard(count, &t.value) == PROVEN_OK, "242 fits a name of 255", "");
#else
        (void)max;
#endif
        const proven_u8str_view_t nul = { .ptr = (const proven_byte_t *)"a\0b", .size = 3 };
        bool ok = true;
        const proven_u8str_view_t bad[] = { sv("a/b"), sv("../x"), nul, sv("a.pvtmp"), { .ptr = NULL, .size = 1 },
#if defined(_WIN32) || defined(_WIN64)
            sv("a\\b"), sv("a:b"), sv("a?"), sv("a*"), sv("a|"), sv("a\""), sv("<"), sv(">"), sv("a\x01"),
#endif
        };
        for (size_t i = 0; i < sizeof bad / sizeof bad[0]; ++i) {
            ok = ok && proven_fs_temp_create(count, dir, bad[i]).err == PROVEN_ERR_INVALID_ARG && proven_fs_temp_dir_create(count, dir, bad[i]).err == PROVEN_ERR_INVALID_ARG;
            if (!ok) { printf("prefix %zu\n", i); break; }
        }
        PROVEN_TEST_ASSERT(ok, "a separator, a NUL, a staging name's end, NULL - and on Windows what is no name there", "");
        PROVEN_TEST_ASSERT(proven_fs_temp_create(count, (proven_u8str_view_t){ 0 }, sv("a")).err == PROVEN_ERR_INVALID_ARG && proven_fs_temp_create(count, nul, sv("a")).err == PROVEN_ERR_INVALID_ARG &&
                           proven_fs_temp_create((proven_allocator_t){ 0 }, dir, sv("a")).err == PROVEN_ERR_INVALID_ARG && proven_fs_temp_dir((proven_allocator_t){ 0 }).err == PROVEN_ERR_INVALID_ARG &&
                           proven_fs_temp_discard(count, NULL) == PROVEN_ERR_INVALID_ARG && proven_fs_temp_keep(NULL) == PROVEN_ERR_INVALID_ARG, "no directory, one with a NUL, no allocator, NULL", "");
        proven_fs_temp_forget(count, NULL);
        proven_result_u8str_t no = proven_u8str_create_from_view(g_heap, dir);
        PROVEN_TEST_ASSERT(proven_u8str_append_grow(g_heap, &no.value, sv("/not-here")) == PROVEN_OK, "a name", "");
        PROVEN_TEST_ASSERT(proven_fs_temp_create(count, proven_u8str_as_view(&no.value), sv("a")).err == PROVEN_ERR_NOT_FOUND && proven_fs_temp_dir_create(count, proven_u8str_as_view(&no.value), sv("a")).err == PROVEN_ERR_NOT_FOUND,
                           "a directory that is not there: NOT_FOUND", "");
        proven_u8str_destroy(g_heap, &no.value);
        PROVEN_TEST_ASSERT(g_live == 0 && entries(dir) == 0, "nothing kept, nothing made", "");
        int worked = 0;
        for (long n = 0; n < 40 && worked < 2; ++n) {
            g_allow = n;
            t = proven_fs_temp_create(count, dir, sv("m"));
            g_allow = -1;
            if (t.err == PROVEN_OK) { worked++; PROVEN_TEST_ASSERT(proven_fs_temp_discard(count, &t.value) == PROVEN_OK, "gone", ""); }
            else PROVEN_TEST_ASSERT(t.err == PROVEN_ERR_NOMEM && !t.value.open, "NOMEM", "");
            PROVEN_TEST_ASSERT(g_live == 0 && entries(dir) == 0, "each allocation failed in turn: no file left, no memory kept", "");
        }
        worked = 0;
        for (long n = 0; n < 40 && worked < 1; ++n) {
            g_allow = n;
            proven_result_u8str_t d = proven_fs_temp_dir_create(count, dir, sv("m"));
            g_allow = -1;
            if (d.err == PROVEN_OK) { worked++; PROVEN_TEST_ASSERT(proven_fs_rmdir(g_heap, proven_u8str_as_view(&d.value)) == PROVEN_OK, "gone", ""); proven_u8str_destroy(count, &d.value); }
            PROVEN_TEST_ASSERT(g_live == 0 && entries(dir) == 0, "and for a directory", "");
        }
        /* A directory given with its separator, and its name used as it is. */
        proven_result_u8str_t slash = proven_u8str_create_from_view(g_heap, dir);
        PROVEN_TEST_ASSERT(proven_u8str_append_grow(g_heap, &slash.value, sv("/")) == PROVEN_OK, "a name", "");
        t = proven_fs_temp_create(g_heap, proven_u8str_as_view(&slash.value), sv("s"));
        PROVEN_TEST_ASSERT(t.err == PROVEN_OK && proven_u8str_as_view(&t.value.path).size == dir.size + 1 + 1 + 13 && proven_fs_temp_discard(g_heap, &t.value) == PROVEN_OK, "no second separator", "");
        proven_u8str_destroy(g_heap, &slash.value);
    }

    PROVEN_TEST_ASSERT(proven_fs_rmdir(g_heap, dir) == PROVEN_OK, "and our directory goes, empty", "");
    proven_u8str_destroy(g_heap, &made.value);
    proven_u8str_destroy(g_heap, &usual.value);
    PROVEN_TEST_PASS("temporary files are made safely and leave nothing behind.");
    return 0;
}
