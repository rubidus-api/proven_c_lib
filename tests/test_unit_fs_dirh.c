/* SPDX-License-Identifier: MIT */
#include "proven.h"
#include "proven_test.h"
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#if defined(_WIN32) || defined(_WIN64)
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

/* RFC-0070 P1: a directory handle, and one name at a time under it, never following a link there. */

static proven_allocator_t g_heap;
static proven_u8str_view_t sv(const char *s) { return (proven_u8str_view_t){ .ptr = (const proven_byte_t *)s, .size = strlen(s) }; }

static char g_root[512];   /* the test's own directory: shared/ (the handle's) and outside/ (where links point) */

static proven_u8str_view_t at(char *buf, const char *a, const char *b) {
    snprintf(buf, 1024, "%s/%s%s%s", g_root, a, b[0] ? "/" : "", b);
    return sv(buf);
}

static void put(proven_fs_dirh_t d, const char *name, const char *text) {
    proven_result_file_t f = proven_fs_open_at(d, sv(name), PROVEN_FS_WRITE | PROVEN_FS_CREATE | PROVEN_FS_TRUNC);
    PROVEN_TEST_ASSERT(f.err == PROVEN_OK, "a file made under the handle", name);
    PROVEN_TEST_ASSERT(proven_fs_write_all(f.value, proven_mem_view_from_u8(sv(text))) == PROVEN_OK && proven_fs_close(f.value) == PROVEN_OK, "written", name);
}

static proven_size_t text_of(proven_fs_dirh_t d, const char *name, char *out, proven_size_t cap) {
    proven_result_file_t f = proven_fs_open_at(d, sv(name), PROVEN_FS_READ);
    if (f.err != PROVEN_OK) return (proven_size_t)-1;
    proven_result_size_t n = proven_fs_read(f.value, (proven_mem_mut_t){ .ptr = (proven_byte_t *)out, .size = cap - 1 });
    (void)proven_fs_close(f.value);
    const proven_size_t got = n.err == PROVEN_OK ? n.value : 0;
    out[got] = '\0';
    return got;
}

/* The race: a second thread puts a file and a link to outside/secret at shared/racer, over and over. */
static atomic_int g_stop;
static atomic_long g_swaps;
static void swapper(void *ctx) {
    (void)ctx;
    char a[1024], b[1024], t[1024];
    snprintf(t, sizeof t, "%s/outside/secret", g_root);
    while (!atomic_load(&g_stop)) {
        (void)proven_fs_remove(g_heap, at(a, "shared", "tl"));
        if (proven_fs_symlink(g_heap, sv(t), at(a, "shared", "tl")) == PROVEN_OK)
            (void)proven_fs_rename(g_heap, at(a, "shared", "tl"), at(b, "shared", "racer"));
        (void)proven_fs_write_file(g_heap, at(a, "shared", "tf"), proven_mem_view_from_u8(sv("inside")));
        (void)proven_fs_rename(g_heap, at(a, "shared", "tf"), at(b, "shared", "racer"));
        atomic_fetch_add(&g_swaps, 1);
    }
}

int main(void) {
    g_heap = proven_heap_allocator();
    PROVEN_TEST_SUITE("files under a directory handle", "RFC-0070 P1.",
                      "Inspect proven_fs_*_at, proven_fs_dirh_*, and proven_sys_fs_*_at in platform/proven_sys_fs.c.");
    char p[1024], q[1024], buf[256];

    proven_result_u8str_t usual = proven_fs_temp_dir(g_heap);
    PROVEN_TEST_ASSERT(usual.err == PROVEN_OK, "the usual place", "");
    proven_result_u8str_t made = proven_fs_temp_dir_create(g_heap, proven_u8str_as_view(&usual.value), sv("proven-dirh-"));
    PROVEN_TEST_ASSERT(made.err == PROVEN_OK, "a directory of our own", "");
    snprintf(g_root, sizeof g_root, "%.*s", (int)proven_u8str_as_view(&made.value).size, (const char *)proven_u8str_as_view(&made.value).ptr);
    PROVEN_TEST_ASSERT(proven_fs_mkdir(g_heap, at(p, "shared", "")) == PROVEN_OK && proven_fs_mkdir(g_heap, at(p, "outside", "")) == PROVEN_OK &&
                       proven_fs_write_file(g_heap, at(p, "outside", "secret"), proven_mem_view_from_u8(sv("secret"))) == PROVEN_OK &&
                       proven_fs_mkdir(g_heap, at(p, "outside", "sub")) == PROVEN_OK, "shared/ and outside/", "");

    proven_result_dirh_t root = proven_fs_dirh_open(g_heap, at(p, "shared", ""));
    PROVEN_TEST_ASSERT(root.err == PROVEN_OK, "the shared folder opens", "");
    const proven_fs_dirh_t d = root.value;

    PROVEN_TEST_SECTION("the root", "By path, following links; a file or nothing is refused.", "");
    {
        PROVEN_TEST_ASSERT(proven_fs_dirh_open(g_heap, at(p, "outside", "secret")).err == PROVEN_ERR_INVALID_STATE, "a file is not a directory", "");
        PROVEN_TEST_ASSERT(proven_fs_dirh_open(g_heap, at(p, "none", "")).err == PROVEN_ERR_NOT_FOUND, "nothing there", "");
        PROVEN_TEST_ASSERT(proven_fs_dirh_open((proven_allocator_t){ 0 }, at(p, "shared", "")).err == PROVEN_ERR_INVALID_ARG, "no allocator", "");
        const proven_fs_dirh_t none = { 0 };
        PROVEN_TEST_ASSERT(proven_fs_open_at(none, sv("a"), PROVEN_FS_READ).err == PROVEN_ERR_INVALID_ARG &&
                           proven_fs_mkdir_at(none, sv("a")) == PROVEN_ERR_INVALID_ARG, "a zeroed handle is none", "");
        proven_fs_dirh_close(none);
        proven_fs_stat_t st = { 0 }, st2 = { 0 };
        PROVEN_TEST_ASSERT(proven_fs_dirh_stat(d, &st) == PROVEN_OK && st.type == PROVEN_FS_TYPE_DIR &&
                           proven_fs_stat(g_heap, at(p, "shared", ""), &st2) == PROVEN_OK && st.ino == st2.ino && st.dev == st2.dev,
                           "the handle is the directory the path names", "");
    }

    PROVEN_TEST_SECTION("the name rule", "One component, before any system call.", "");
    {
        static char longname[PROVEN_FS_NAME_MAX + 2];
        memset(longname, 'a', sizeof longname - 1);
        const char *bad[] = { "", ".", "..", "a/b", "/a", "a/" };
        for (size_t i = 0; i < sizeof bad / sizeof bad[0]; ++i) {
            PROVEN_TEST_ASSERT(proven_fs_open_at(d, sv(bad[i]), PROVEN_FS_READ | PROVEN_FS_WRITE | PROVEN_FS_CREATE).err == PROVEN_ERR_INVALID_ARG &&
                               proven_fs_mkdir_at(d, sv(bad[i])) == PROVEN_ERR_INVALID_ARG &&
                               proven_fs_remove_at(d, sv(bad[i]), PROVEN_FS_TYPE_FILE) == PROVEN_ERR_INVALID_ARG &&
                               proven_fs_dirh_open_at(d, sv(bad[i])).err == PROVEN_ERR_INVALID_ARG, "refused", bad[i]);
        }
        PROVEN_TEST_ASSERT(proven_fs_mkdir_at(d, (proven_u8str_view_t){ .ptr = (const proven_byte_t *)"a\0b", .size = 3 }) == PROVEN_ERR_INVALID_ARG, "a NUL", "");
        PROVEN_TEST_ASSERT(proven_fs_mkdir_at(d, sv("bad\xff")) == PROVEN_ERR_INVALID_ENCODING, "not UTF-8", "");
        PROVEN_TEST_ASSERT(proven_fs_mkdir_at(d, sv(longname)) == PROVEN_ERR_OUT_OF_BOUNDS, "longer than PROVEN_FS_NAME_MAX", "");
        longname[PROVEN_FS_NAME_MAX] = '\0';
        const proven_err_t e = proven_fs_mkdir_at(d, sv(longname));
        PROVEN_TEST_ASSERT(e != PROVEN_ERR_OUT_OF_BOUNDS && e != PROVEN_ERR_INVALID_ARG && e != PROVEN_OK, "PROVEN_FS_NAME_MAX bytes reach the system, which refuses them", proven_err_name(e));
#if defined(_WIN32) || defined(_WIN64)
        const char *win[] = { "a\\b", "a:s", "a*", "a?", "a\"", "a<", "a>", "a|", "a\x01", "a.", "a ", "CON", "nul", "Nul.txt", "com1", "LPT9.x", "aux .txt" };
        for (size_t i = 0; i < sizeof win / sizeof win[0]; ++i)
            PROVEN_TEST_ASSERT(proven_fs_mkdir_at(d, sv(win[i])) == PROVEN_ERR_INVALID_ARG, "refused on Windows", win[i]);
        PROVEN_TEST_ASSERT(proven_fs_mkdir_at(d, sv("com0")) == PROVEN_OK && proven_fs_mkdir_at(d, sv("console")) == PROVEN_OK &&
                           proven_fs_remove_at(d, sv("com0"), PROVEN_FS_TYPE_DIR) == PROVEN_OK &&
                           proven_fs_remove_at(d, sv("console"), PROVEN_FS_TYPE_DIR) == PROVEN_OK, "names that only look like devices", "");
#else
        PROVEN_TEST_ASSERT(proven_fs_mkdir_at(d, sv("a:b\\c.")) == PROVEN_OK && proven_fs_remove_at(d, sv("a:b\\c."), PROVEN_FS_TYPE_DIR) == PROVEN_OK,
                           "on POSIX `:`, `\\` and a final dot are ordinary", "");
#endif
    }

    PROVEN_TEST_SECTION("files and directories", "Made, read, listed, removed under the handle.", "");
    {
        put(d, "a.txt", "hello");
        PROVEN_TEST_ASSERT(text_of(d, "a.txt", buf, sizeof buf) == 5 && strcmp(buf, "hello") == 0, "read back", "");
        PROVEN_TEST_ASSERT(proven_fs_open_at(d, sv("a.txt"), PROVEN_FS_WRITE | PROVEN_FS_CREATE_NEW).err == PROVEN_ERR_EXISTS, "CREATE_NEW on a taken name", "");
        PROVEN_TEST_ASSERT(proven_fs_open_at(d, sv("b.txt"), PROVEN_FS_READ).err == PROVEN_ERR_NOT_FOUND, "nothing there", "");
        PROVEN_TEST_ASSERT(proven_fs_open_at(d, sv("a.txt"), PROVEN_FS_TRUNC).err == PROVEN_ERR_INVALID_ARG &&
                           proven_fs_open_at(d, sv("a.txt"), (proven_fs_mode_t)(1 << 9)).err == PROVEN_ERR_INVALID_ARG, "the modes of proven_fs_open", "");
        proven_result_file_t ap = proven_fs_open_at(d, sv("a.txt"), PROVEN_FS_APPEND);
        PROVEN_TEST_ASSERT(ap.err == PROVEN_OK && proven_fs_write_all(ap.value, proven_mem_view_from_u8(sv(" there"))) == PROVEN_OK &&
                           proven_fs_close(ap.value) == PROVEN_OK && text_of(d, "a.txt", buf, sizeof buf) == 11, "APPEND appends", buf);
        PROVEN_TEST_ASSERT(proven_fs_mkdir_at(d, sv("sub")) == PROVEN_OK && proven_fs_mkdir_at(d, sv("sub")) == PROVEN_ERR_EXISTS &&
                           proven_fs_mkdir_at(d, sv("a.txt")) == PROVEN_ERR_EXISTS, "mkdir_at, and a taken name", "");
        proven_result_dirh_t sub = proven_fs_dirh_open_at(d, sv("sub"));
        PROVEN_TEST_ASSERT(sub.err == PROVEN_OK, "the subdirectory opens", "");
        put(sub.value, "in.txt", "x");
        PROVEN_TEST_ASSERT(proven_fs_stat(g_heap, at(p, "shared", "sub/in.txt"), &(proven_fs_stat_t){ 0 }) == PROVEN_OK, "and holds what was made under it", "");

        PROVEN_TEST_ASSERT(proven_fs_open_at(d, sv("sub"), PROVEN_FS_READ).err == PROVEN_ERR_INVALID_STATE, "a directory is not opened as a file", "");
        PROVEN_TEST_ASSERT(proven_fs_dirh_open_at(d, sv("a.txt")).err == PROVEN_ERR_INVALID_STATE, "nor a file as a directory", "");
        PROVEN_TEST_ASSERT(proven_fs_remove_at(d, sv("sub"), PROVEN_FS_TYPE_FILE) == PROVEN_ERR_INVALID_STATE &&
                           proven_fs_remove_at(d, sv("a.txt"), PROVEN_FS_TYPE_DIR) == PROVEN_ERR_INVALID_STATE &&
                           proven_fs_remove_at(d, sv("sub"), PROVEN_FS_TYPE_DIR) == PROVEN_ERR_INVALID_STATE &&
                           proven_fs_remove_at(d, sv("a.txt"), PROVEN_FS_TYPE_OTHER) == PROVEN_ERR_INVALID_ARG,
                           "the other kind, a full directory, another kind: refused", "");
        PROVEN_TEST_ASSERT(proven_fs_remove_at(sub.value, sv("in.txt"), PROVEN_FS_TYPE_FILE) == PROVEN_OK &&
                           proven_fs_remove_at(sub.value, sv("in.txt"), PROVEN_FS_TYPE_FILE) == PROVEN_ERR_NOT_FOUND, "a file removed, then not there", "");
        proven_fs_dirh_close(sub.value);
        PROVEN_TEST_ASSERT(proven_fs_remove_at(d, sv("sub"), PROVEN_FS_TYPE_DIR) == PROVEN_OK, "an empty directory removed", "");

        /* Listing: each entry's dev and ino are what stat_at says of it; two listings each start at the start. */
        put(d, "b.txt", "b");
        for (int round = 0; round < 2; ++round) {
            proven_result_dir_t it = proven_fs_dir_open_dirh(d);
            PROVEN_TEST_ASSERT(it.err == PROVEN_OK, "a listing of the handle", "");
            int seen = 0;
            proven_fs_dir_entry_t e;
            proven_err_t r;
            while ((r = proven_fs_dir_next(&it.value, &e)) == PROVEN_OK) {
                char n[256];
                snprintf(n, sizeof n, "%.*s", (int)e.name.size, (const char *)e.name.ptr);
                proven_fs_stat_t st = { 0 };
                PROVEN_TEST_ASSERT(proven_fs_stat_at(d, e.name, &st) == PROVEN_OK && st.dev == e.dev && st.ino == e.ino && e.ino != 0,
                                   "an entry's dev and ino are the name's", n);
                seen += strcmp(n, "a.txt") == 0 || strcmp(n, "b.txt") == 0;
            }
            PROVEN_TEST_ASSERT(r == PROVEN_ERR_EOF && seen == 2, "both files, from the start, each time", "");
            proven_fs_dir_close(&it.value);
        }
        proven_result_dir_t byp = proven_fs_dir_open(g_heap, at(p, "shared", ""));
        proven_fs_dir_entry_t e;
        bool same = byp.err == PROVEN_OK;
        while (same && proven_fs_dir_next(&byp.value, &e) == PROVEN_OK) {
            proven_fs_stat_t st = { 0 };
            same = proven_fs_stat_at(d, e.name, &st) == PROVEN_OK && st.dev == e.dev && st.ino == e.ino;
        }
        proven_fs_dir_close(&byp.value);
        PROVEN_TEST_ASSERT(same, "the listing by path gives the same ids", "");
    }

    /* Windows makes a symlink only for an administrator or in Developer Mode: elsewhere the link and race
     * sections cannot set up, and say so. Everywhere else a refusal is a failure. */
    char t[1024];
    snprintf(t, sizeof t, "%s/outside/secret", g_root);
    const proven_err_t made_link = proven_fs_symlink(g_heap, sv(t), at(p, "shared", "lf"));
#if defined(_WIN32) || defined(_WIN64)
    const bool links = made_link == PROVEN_OK;
    if (!links) fprintf(stderr, "[PROVEN][TEST][NOTE] no symlinks here (%s): the link and race sections did not run\n", proven_err_name(made_link));
#else
    const bool links = true;
#endif
    PROVEN_TEST_SECTION("links are not followed", "A symlink out of the folder, to a file and to a directory, and one to nothing.", "");
    if (links) {
        PROVEN_TEST_ASSERT(made_link == PROVEN_OK, "a link to outside/secret", proven_err_name(made_link));
        snprintf(t, sizeof t, "%s/outside/sub", g_root);
        PROVEN_TEST_ASSERT(proven_fs_symlink(g_heap, sv(t), at(p, "shared", "ld")) == PROVEN_OK, "a link to outside/sub", "");
        PROVEN_TEST_ASSERT(proven_fs_symlink(g_heap, sv("nowhere"), at(p, "shared", "ln")) == PROVEN_OK, "a link to nothing", "");
        const proven_fs_mode_t modes[] = { PROVEN_FS_READ, PROVEN_FS_WRITE, PROVEN_FS_WRITE | PROVEN_FS_TRUNC, PROVEN_FS_APPEND,
                                           PROVEN_FS_WRITE | PROVEN_FS_CREATE, PROVEN_FS_WRITE | PROVEN_FS_CREATE | PROVEN_FS_TRUNC,
                                           PROVEN_FS_WRITE | PROVEN_FS_CREATE_NEW };
        const char *links[] = { "lf", "ld", "ln" };
        for (size_t l = 0; l < 3; ++l) {
            for (size_t m = 0; m < sizeof modes / sizeof modes[0]; ++m)
                PROVEN_TEST_ASSERT(proven_fs_open_at(d, sv(links[l]), modes[m]).err == PROVEN_ERR_IS_LINK, "open refuses a link", links[l]);
            PROVEN_TEST_ASSERT(proven_fs_dirh_open_at(d, sv(links[l])).err == PROVEN_ERR_IS_LINK, "so does a directory open", links[l]);
            PROVEN_TEST_ASSERT(proven_fs_mkdir_at(d, sv(links[l])) == PROVEN_ERR_IS_LINK, "and a mkdir over it", links[l]);
            proven_fs_stat_t st = { 0 };
            PROVEN_TEST_ASSERT(proven_fs_stat_at(d, sv(links[l]), &st) == PROVEN_OK && st.is_link && st.type == PROVEN_FS_TYPE_OTHER,
                               "stat_at reports a link as one", links[l]);
        }
        char back[64];
        proven_result_mem_mut_t sec = proven_fs_read_all(g_heap, at(p, "outside", "secret"));
        snprintf(back, sizeof back, "%.*s", (int)sec.value.size, (const char *)sec.value.ptr);
        g_heap.free_fn(g_heap.ctx, sec.value.ptr);
        PROVEN_TEST_ASSERT(strcmp(back, "secret") == 0, "outside/secret untouched by the truncating opens", back);

        /* The link's own times, not the target's. */
        proven_fs_stat_t before = { 0 }, after = { 0 };
        PROVEN_TEST_ASSERT(proven_fs_stat(g_heap, at(p, "outside", "secret"), &before) == PROVEN_OK, "the target's times", "");
        const proven_err_t te = proven_fs_set_times_at(d, sv("lf"), 1000000000, PROVEN_FS_TIME_KEEP, 1000000000, 0);
        PROVEN_TEST_ASSERT(te == PROVEN_OK, "set_times_at on a link", proven_err_name(te));
        PROVEN_TEST_ASSERT(proven_fs_stat(g_heap, at(p, "outside", "secret"), &after) == PROVEN_OK &&
                           after.modified_at == before.modified_at && after.modified_ns == before.modified_ns, "left the target's alone", "");

        /* Renamed and removed: the link itself, never the target. */
        PROVEN_TEST_ASSERT(proven_fs_rename_at(d, sv("lf"), d, sv("lf2"), false) == PROVEN_OK, "a link renamed", "");
        proven_fs_stat_t st = { 0 };
        PROVEN_TEST_ASSERT(proven_fs_stat_at(d, sv("lf2"), &st) == PROVEN_OK && st.is_link, "still a link", "");
        for (size_t l = 0; l < 3; ++l) {
            const char *n = l == 0 ? "lf2" : links[l];
            PROVEN_TEST_ASSERT(proven_fs_remove_at(d, sv(n), PROVEN_FS_TYPE_DIR) == PROVEN_ERR_INVALID_STATE, "a link is not removed as a directory", n);
            PROVEN_TEST_ASSERT(proven_fs_remove_at(d, sv(n), PROVEN_FS_TYPE_FILE) == PROVEN_OK, "it is removed as a file", n);
        }
        PROVEN_TEST_ASSERT(proven_fs_stat(g_heap, at(p, "outside", "secret"), &st) == PROVEN_OK &&
                           proven_fs_stat(g_heap, at(p, "outside", "sub"), &st) == PROVEN_OK && st.type == PROVEN_FS_TYPE_DIR, "the targets are still there", "");
#if defined(_WIN32) || defined(_WIN64)
        /* A junction: the other kind of link Windows has, made by any user. */
        char cmd[2400], jl[1024], jt[1024];
        snprintf(jl, sizeof jl, "%s\\shared\\lj", g_root);
        snprintf(jt, sizeof jt, "%s\\outside\\sub", g_root);
        for (char *c = jl; *c; ++c) if (*c == '/') *c = '\\';
        for (char *c = jt; *c; ++c) if (*c == '/') *c = '\\';
        snprintf(cmd, sizeof cmd, "cmd /c mklink /J \"%s\" \"%s\" >nul 2>nul", jl, jt);
        if (system(cmd) == 0) {
            PROVEN_TEST_ASSERT(proven_fs_open_at(d, sv("lj"), PROVEN_FS_READ).err == PROVEN_ERR_IS_LINK &&
                               proven_fs_dirh_open_at(d, sv("lj")).err == PROVEN_ERR_IS_LINK &&
                               proven_fs_mkdir_at(d, sv("lj")) == PROVEN_ERR_IS_LINK, "a junction is a link", "");
            PROVEN_TEST_ASSERT(proven_fs_stat_at(d, sv("lj"), &st) == PROVEN_OK && st.is_link, "stat_at says so", "");
            PROVEN_TEST_ASSERT(proven_fs_remove_at(d, sv("lj"), PROVEN_FS_TYPE_DIR) == PROVEN_ERR_INVALID_STATE &&
                               proven_fs_remove_at(d, sv("lj"), PROVEN_FS_TYPE_FILE) == PROVEN_OK, "removed as a link", "");
            PROVEN_TEST_ASSERT(proven_fs_stat(g_heap, at(p, "outside", "sub"), &st) == PROVEN_OK && st.type == PROVEN_FS_TYPE_DIR, "its target stays", "");
        } else {
            fprintf(stderr, "[PROVEN][TEST][NOTE] mklink /J refused here: the junction checks did not run\n");
        }
#endif
    }

    PROVEN_TEST_SECTION("rename across two handles", "With and without replace; the read-only rule.", "");
    {
        PROVEN_TEST_ASSERT(proven_fs_mkdir_at(d, sv("x")) == PROVEN_OK && proven_fs_mkdir_at(d, sv("y")) == PROVEN_OK, "two folders", "");
        proven_result_dirh_t x = proven_fs_dirh_open_at(d, sv("x")), y = proven_fs_dirh_open_at(d, sv("y"));
        PROVEN_TEST_ASSERT(x.err == PROVEN_OK && y.err == PROVEN_OK, "two handles", "");
        put(x.value, "f", "one");
        put(y.value, "g", "two");
        const proven_err_t mv = proven_fs_rename_at(x.value, sv("f"), y.value, sv("h"), false);
        PROVEN_TEST_ASSERT(mv == PROVEN_OK, "moved from one to the other", proven_err_name(mv));
        const proven_err_t gone = proven_fs_open_at(x.value, sv("f"), PROVEN_FS_READ).err;
        PROVEN_TEST_ASSERT(text_of(y.value, "h", buf, sizeof buf) == 3 && gone == PROVEN_ERR_NOT_FOUND, "there, and not here", proven_err_name(gone));
        const proven_err_t nr = proven_fs_rename_at(y.value, sv("h"), y.value, sv("g"), false);
        PROVEN_TEST_ASSERT(nr == PROVEN_ERR_EXISTS || nr == PROVEN_ERR_UNSUPPORTED, "without replace a taken name stays", proven_err_name(nr));
#if defined(__linux__) || defined(_WIN32) || defined(_WIN64)
        PROVEN_TEST_ASSERT(nr == PROVEN_ERR_EXISTS, "here the system refuses it in the one step", proven_err_name(nr));
#endif
        PROVEN_TEST_ASSERT(text_of(y.value, "g", buf, sizeof buf) == 3 && strcmp(buf, "two") == 0, "and is not replaced", buf);
        PROVEN_TEST_ASSERT(proven_fs_chmod(g_heap, at(p, "shared", "y/g"), PROVEN_FS_PERM_OWNER_R) == PROVEN_OK, "g made read-only", "");
        PROVEN_TEST_ASSERT(proven_fs_rename_at(y.value, sv("h"), y.value, sv("g"), true) == PROVEN_ERR_PERMISSION &&
                           text_of(y.value, "g", buf, sizeof buf) == 3 && strcmp(buf, "two") == 0, "a read-only file is not replaced", buf);
        PROVEN_TEST_ASSERT(proven_fs_chmod(g_heap, at(p, "shared", "y/g"), PROVEN_FS_PERM_DEFAULT) == PROVEN_OK &&
                           proven_fs_rename_at(y.value, sv("h"), y.value, sv("g"), true) == PROVEN_OK &&
                           text_of(y.value, "g", buf, sizeof buf) == 3 && strcmp(buf, "one") == 0, "with replace and the mark lifted, it is", buf);
        PROVEN_TEST_ASSERT(proven_fs_rename_at(y.value, sv("none"), x.value, sv("z"), false) == PROVEN_ERR_NOT_FOUND, "nothing to rename", "");
        PROVEN_TEST_ASSERT(proven_fs_remove_at(y.value, sv("g"), PROVEN_FS_TYPE_FILE) == PROVEN_OK, "", "");
        proven_fs_dirh_close(x.value);
        proven_fs_dirh_close(y.value);
        PROVEN_TEST_ASSERT(proven_fs_remove_at(d, sv("x"), PROVEN_FS_TYPE_DIR) == PROVEN_OK && proven_fs_remove_at(d, sv("y"), PROVEN_FS_TYPE_DIR) == PROVEN_OK, "", "");
    }

    PROVEN_TEST_SECTION("times and the larger stat", "Set to the 100 ns both platforms keep; KEEP keeps; links counted.", "");
    {
        proven_result_file_t f = proven_fs_open_at(d, sv("a.txt"), PROVEN_FS_READ | PROVEN_FS_WRITE);
        PROVEN_TEST_ASSERT(f.err == PROVEN_OK, "", "");
        PROVEN_TEST_ASSERT(proven_fs_set_times(f.value, 1500000000, 300, 1700000000, 123456700) == PROVEN_OK, "set", "");
        proven_fs_stat_t st = { 0 };
        PROVEN_TEST_ASSERT(proven_fs_fstat(f.value, &st) == PROVEN_OK && st.modified_at == 1700000000 && st.modified_ns == 123456700 &&
                           st.accessed_at == 1500000000 && st.accessed_ns == 300 && st.type == PROVEN_FS_TYPE_FILE && st.size == 11 &&
                           st.links == 1 && !st.is_link && st.changed_at > 1700000000, "read back to the 100 ns", "");
        PROVEN_TEST_ASSERT(proven_fs_set_times(f.value, 0, PROVEN_FS_TIME_KEEP, 1600000000, 0) == PROVEN_OK &&
                           proven_fs_fstat(f.value, &st) == PROVEN_OK && st.modified_at == 1600000000 && st.modified_ns == 0 &&
                           st.accessed_at == 1500000000, "KEEP leaves the access time", "");
        PROVEN_TEST_ASSERT(proven_fs_set_times(f.value, 0, 1000000000u, 0, 0) == PROVEN_ERR_INVALID_ARG, "a nanosecond count out of range", "");
        PROVEN_TEST_ASSERT(proven_fs_set_times_at(d, sv("b.txt"), 1400000000, 0, 1400000000, 500) == PROVEN_OK &&
                           proven_fs_stat_at(d, sv("b.txt"), &st) == PROVEN_OK && st.modified_at == 1400000000 && st.modified_ns == 500, "by name", "");
        PROVEN_TEST_ASSERT(proven_fs_link(g_heap, at(p, "shared", "a.txt"), at(q, "shared", "a2.txt")) == PROVEN_OK &&
                           proven_fs_fstat(f.value, &st) == PROVEN_OK && st.links == 2 &&
                           proven_fs_stat(g_heap, at(p, "shared", "a2.txt"), &st) == PROVEN_OK && st.links == 2 && !st.is_link, "two names, two links", "");
        PROVEN_TEST_ASSERT(proven_fs_remove_at(d, sv("a2.txt"), PROVEN_FS_TYPE_FILE) == PROVEN_OK, "", "");

        /* A name in another case: Windows compares names without case, and final_name gives the one stored. */
        proven_result_file_t up = proven_fs_open_at(d, sv("A.TXT"), PROVEN_FS_READ);
#if defined(_WIN32) || defined(_WIN64)
        proven_fs_stat_t s2 = { 0 };
        PROVEN_TEST_ASSERT(up.err == PROVEN_OK && proven_fs_fstat(up.value, &s2) == PROVEN_OK &&
                           proven_fs_stat_at(d, sv("a.txt"), &st) == PROVEN_OK && s2.ino == st.ino, "A.TXT is a.txt on Windows", "");
        proven_result_u8str_t real = proven_fs_final_name(g_heap, up.value);
        const proven_u8str_view_t rv = proven_u8str_as_view(&real.value);
        PROVEN_TEST_ASSERT(real.err == PROVEN_OK && rv.size > 5 && memcmp(rv.ptr + rv.size - 5, "a.txt", 5) == 0, "and its name on disk is a.txt", "");
        proven_u8str_destroy(g_heap, &real.value);
        (void)proven_fs_close(up.value);
#else
        PROVEN_TEST_ASSERT(up.err == PROVEN_ERR_NOT_FOUND || up.err == PROVEN_OK, "a case-sensitive file system, or one that is not", proven_err_name(up.err));
        if (up.err == PROVEN_OK) (void)proven_fs_close(up.value);
#endif

        /* The name on disk. */
        proven_result_u8str_t fin = proven_fs_final_name(g_heap, f.value);
        PROVEN_TEST_ASSERT(fin.err == PROVEN_OK || fin.err == PROVEN_ERR_UNSUPPORTED, "final_name", proven_err_name(fin.err));
        if (fin.err == PROVEN_OK) {
            const proven_u8str_view_t v = proven_u8str_as_view(&fin.value);
            const proven_u8str_view_t tail = sv("shared" "\x2f" "a.txt");
            const proven_u8str_view_t wtail = sv("shared\\a.txt");
            const bool ends = v.size > tail.size && (memcmp(v.ptr + v.size - tail.size, tail.ptr, tail.size) == 0 ||
                                                    memcmp(v.ptr + v.size - wtail.size, wtail.ptr, wtail.size) == 0);
            PROVEN_TEST_ASSERT(ends && v.size == fin.value.internal.cap, "counted final name", "Check the path suffix and capacity.");
            proven_u8str_destroy(g_heap, &fin.value);
        }
        PROVEN_TEST_ASSERT(proven_fs_close(f.value) == PROVEN_OK, "", "");
        PROVEN_TEST_ASSERT(proven_fs_stat(g_heap, at(p, "shared", "a.txt"), &st) == PROVEN_OK && !st.is_link && st.links == 1, "the path form fills the new fields too", "");
    }

    PROVEN_TEST_SECTION("a link swapped in", "Between any check and the open: the open never lands outside.", "");
    if (links) {
        proven_fs_stat_t secret = { 0 };
        PROVEN_TEST_ASSERT(proven_fs_stat(g_heap, at(p, "outside", "secret"), &secret) == PROVEN_OK, "", "");
        proven_thread_t t = { 0 };
        atomic_store(&g_stop, 0);
        PROVEN_TEST_ASSERT(proven_thread_create(&t, NULL, swapper, NULL) == PROVEN_OK, "the swapper", "");
        long opened = 0, refused = 0, outside = 0;
        for (int i = 0; i < 4000; ++i) {
            proven_fs_stat_t pre = { 0 };
            (void)proven_fs_stat_at(d, sv("racer"), &pre);   /* a check a caller might make first: it proves nothing */
            proven_result_file_t f = proven_fs_open_at(d, sv("racer"), PROVEN_FS_READ);
            if (f.err == PROVEN_OK) {
                proven_fs_stat_t st = { 0 };
                if (proven_fs_fstat(f.value, &st) == PROVEN_OK && st.ino == secret.ino && st.dev == secret.dev) outside++;
                opened++;
                (void)proven_fs_close(f.value);
            } else if (f.err == PROVEN_ERR_IS_LINK) {
                refused++;
            }
        }
        atomic_store(&g_stop, 1);
        PROVEN_TEST_ASSERT(proven_thread_join(&t) == PROVEN_OK, "", "");
        char note[128];
        snprintf(note, sizeof note, "%ld opened, %ld refused as links, %ld swaps", opened, refused, (long)atomic_load(&g_swaps));
        PROVEN_TEST_ASSERT(outside == 0, "never the file outside", note);
        PROVEN_TEST_ASSERT(opened > 0 && refused > 0, "both were met", note);
        (void)proven_fs_remove_at(d, sv("racer"), PROVEN_FS_TYPE_FILE);
        (void)proven_fs_remove_at(d, sv("tl"), PROVEN_FS_TYPE_FILE);
        (void)proven_fs_remove_at(d, sv("tf"), PROVEN_FS_TYPE_FILE);
    }

    PROVEN_TEST_ASSERT(proven_fs_remove_at(d, sv("a.txt"), PROVEN_FS_TYPE_FILE) == PROVEN_OK &&
                       proven_fs_remove_at(d, sv("b.txt"), PROVEN_FS_TYPE_FILE) == PROVEN_OK, "", "");
    proven_fs_dirh_close(d);
    PROVEN_TEST_ASSERT(proven_fs_remove(g_heap, at(p, "outside", "secret")) == PROVEN_OK && proven_fs_rmdir(g_heap, at(p, "outside", "sub")) == PROVEN_OK &&
                       proven_fs_rmdir(g_heap, at(p, "outside", "")) == PROVEN_OK && proven_fs_rmdir(g_heap, at(p, "shared", "")) == PROVEN_OK &&
                       proven_fs_rmdir(g_heap, proven_u8str_as_view(&made.value)) == PROVEN_OK, "nothing left", "");
    proven_u8str_destroy(g_heap, &made.value);
    proven_u8str_destroy(g_heap, &usual.value);
    PROVEN_TEST_PASS("one name at a time under a handle, and a link is never followed.");
    return 0;
}
