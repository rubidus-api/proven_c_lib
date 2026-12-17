/* SPDX-License-Identifier: MIT */
#include "proven.h"
#include "proven_test.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#if defined(_WIN32) || defined(_WIN64)
#include <windows.h>   /* ole32, to put the caller in a multithreaded apartment */
#endif

static proven_allocator_t g_heap;
static char g_root[512];

static proven_u8str_view_t sv(const char *s) {
    return (proven_u8str_view_t){ .ptr = (const proven_byte_t *)s, .size = strlen(s) };
}

static proven_u8str_view_t at(const char *rel) {
    static char bufs[8][1024];
    static int next;
    char *b = bufs[next++ & 7];
    snprintf(b, 1024, "%s/%s", g_root, rel);
    return sv(b);
}

static bool there(const char *rel) {
    proven_fs_stat_t st;
    return proven_fs_stat(g_heap, at(rel), &st) == PROVEN_OK;
}

int main(void) {
    g_heap = proven_heap_allocator();

    PROVEN_TEST_SUITE("the OS trash, headless (fs_ops.h)",
        "Verify an item goes to the trash and nowhere else: the freedesktop.org home trash under a temporary XDG_DATA_HOME (info first, Path= escaped, a second item of one name kept apart), and PROVEN_ERR_UNSUPPORTED with the item untouched where there is no trash.",
        "Inspect fs/src/fs_trash.c. POSIX never touches the real home trash: XDG_DATA_HOME points into the test's own directory. On Windows a file goes to the Recycle Bin of a fixed drive.");

    proven_result_u8str_t usual = proven_fs_temp_dir(g_heap);
    PROVEN_TEST_ASSERT(usual.err == PROVEN_OK, "temp base ok", NULL);
    proven_result_u8str_t tdir = proven_fs_temp_dir_create(g_heap, proven_u8str_as_view(&usual.value), sv("test_fs_trash_"));
    proven_u8str_destroy(g_heap, &usual.value);
    PROVEN_TEST_ASSERT(tdir.err == PROVEN_OK, "temp dir ok", NULL);
    proven_u8str_view_t rv = proven_u8str_as_view(&tdir.value);
    PROVEN_TEST_ASSERT(rv.size < sizeof g_root, "temp path fits", NULL);
    memcpy(g_root, rv.ptr, rv.size);
    g_root[rv.size] = '\0';

    proven_fs_op_record_t rec = {0};
    proven_fs_op_opts_t o = { .out_rec = &rec, .rec_alloc = g_heap };

#if defined(_WIN32) || defined(_WIN64)
    for (char *c = g_root; *c; ++c) if (*c == '/') *c = '\\';
    PROVEN_TEST_SECTION("the Recycle Bin", "Verify a fixed drive has one, a share has none, and a file goes there.", NULL);
    bool share = true;
    PROVEN_TEST_ASSERT(proven_fs_has_trash(g_heap, sv("\\\\server\\share\\f.txt"), &share) == PROVEN_OK && !share, "a share has no bin", NULL);
    bool bin = false;
    PROVEN_TEST_ASSERT(proven_fs_has_trash(g_heap, at("f.txt"), &bin) == PROVEN_OK, "has_trash answers", NULL);
    PROVEN_TEST_ASSERT(proven_fs_write_file(g_heap, at("f.txt"), proven_mem_view_from_u8(sv("BIN"))) == PROVEN_OK, "write f", NULL);
    if (bin) {
        PROVEN_TEST_ASSERT(proven_fs_trash(g_heap, at("f.txt"), &o) == PROVEN_OK && !there("f.txt"), "recycled", NULL);
        PROVEN_TEST_ASSERT(rec.op == PROVEN_FS_OP_TRASH && rec.err == PROVEN_OK && !rec.reversible, "receipt: where it went is not known", NULL);
        proven_fs_op_record_release(g_heap, &rec);
        /* IFileOperation (D-103): a folder with its files; a missing name; and a caller whose
         * thread is already in a multithreaded apartment (the shell call runs on its own thread). */
        PROVEN_TEST_ASSERT(proven_fs_mkdir(g_heap, at("d")) == PROVEN_OK &&
                           proven_fs_write_file(g_heap, at("d\\in.txt"), proven_mem_view_from_u8(sv("IN"))) == PROVEN_OK,
                           "a folder with a file", NULL);
        PROVEN_TEST_ASSERT(proven_fs_trash(g_heap, at("d"), NULL) == PROVEN_OK && !there("d"), "the folder recycled", NULL);
        PROVEN_TEST_ASSERT(proven_fs_trash(g_heap, at("gone.txt"), NULL) == PROVEN_ERR_NOT_FOUND, "a missing name: NOT_FOUND", NULL);
        HMODULE ole = LoadLibraryW(L"ole32.dll");
        typedef HRESULT (WINAPI *co_init_t)(LPVOID, DWORD);
        typedef void (WINAPI *co_uninit_t)(void);
        co_init_t co_init = ole ? (co_init_t)(void *)GetProcAddress(ole, "CoInitializeEx") : NULL;
        co_uninit_t co_uninit = ole ? (co_uninit_t)(void *)GetProcAddress(ole, "CoUninitialize") : NULL;
        if (co_init && co_uninit && SUCCEEDED(co_init(NULL, COINIT_MULTITHREADED))) {
            PROVEN_TEST_ASSERT(proven_fs_write_file(g_heap, at("mta.txt"), proven_mem_view_from_u8(sv("MTA"))) == PROVEN_OK &&
                               proven_fs_trash(g_heap, at("mta.txt"), NULL) == PROVEN_OK && !there("mta.txt"),
                               "recycled from a thread in a multithreaded apartment", NULL);
            co_uninit();
        }
    } else {
        PROVEN_TEST_ASSERT(proven_fs_trash(g_heap, at("f.txt"), NULL) == PROVEN_ERR_UNSUPPORTED && there("f.txt"), "no bin: UNSUPPORTED, kept", NULL);
        PROVEN_TEST_INFO("the temporary directory is not on a fixed drive: the recycle check ran as a refusal");
    }
#else
    PROVEN_TEST_SECTION("the home trash", "Verify the trash layout, the .trashinfo, a name clash and the receipt.", NULL);
    PROVEN_TEST_ASSERT(proven_fs_mkdir(g_heap, at("xdg")) == PROVEN_OK, "mkdir xdg", NULL);
    PROVEN_TEST_ASSERT(setenv("XDG_DATA_HOME", (const char *)at("xdg").ptr, 1) == 0, "XDG_DATA_HOME set", NULL);
    PROVEN_TEST_ASSERT(proven_fs_mkdir(g_heap, at("w")) == PROVEN_OK, "mkdir w", NULL);
    PROVEN_TEST_ASSERT(proven_fs_write_file(g_heap, at("w/a b%.txt"), proven_mem_view_from_u8(sv("ONE"))) == PROVEN_OK, "write item", NULL);
    bool has = false;
    PROVEN_TEST_ASSERT(proven_fs_has_trash(g_heap, at("w/a b%.txt"), &has) == PROVEN_OK && has, "same file system: a trash", NULL);
    PROVEN_TEST_ASSERT(proven_fs_trash(g_heap, at("w/a b%.txt"), &o) == PROVEN_OK, "trashed", NULL);
    PROVEN_TEST_ASSERT(!there("w/a b%.txt") && there("xdg/Trash/files/a b%.txt") && there("xdg/Trash/info/a b%.txt.trashinfo"),
                       "moved into files/, info written", NULL);
    PROVEN_TEST_ASSERT(rec.reversible && rec.inverse_op == PROVEN_FS_OP_MOVE && rec.backup_or_trash_path.size > 0, "receipt: reversible", NULL);
    proven_fs_op_record_release(g_heap, &rec);
    {
        proven_result_u8str_t info = proven_fs_read_all_u8str(g_heap, at("xdg/Trash/info/a b%.txt.trashinfo"));
        PROVEN_TEST_ASSERT(info.err == PROVEN_OK, "read the info", NULL);
        char text[2048];
        proven_u8str_view_t iv = proven_u8str_as_view(&info.value);
        PROVEN_TEST_ASSERT(iv.size < sizeof text, "info size", NULL);
        memcpy(text, iv.ptr, iv.size);
        text[iv.size] = '\0';
        proven_u8str_destroy(g_heap, &info.value);
        PROVEN_TEST_ASSERT(strncmp(text, "[Trash Info]\nPath=/", 19) == 0, "header and an absolute Path", text);
        PROVEN_TEST_ASSERT(strstr(text, "/w/a%20b%25.txt\n") != NULL, "space and percent escaped as in URLs", text);
        const char *d = strstr(text, "\nDeletionDate=");
        PROVEN_TEST_ASSERT(d && strlen(d) == 14 + 19 + 1 && d[14 + 4] == '-' && d[14 + 10] == 'T' && d[14 + 13] == ':', "DeletionDate YYYY-MM-DDThh:mm:ss", text);
    }
    PROVEN_TEST_ASSERT(proven_fs_write_file(g_heap, at("w/a b%.txt"), proven_mem_view_from_u8(sv("TWO"))) == PROVEN_OK, "a second of that name", NULL);
    PROVEN_TEST_ASSERT(proven_fs_mkdir(g_heap, at("w/dir")) == PROVEN_OK, "a directory too", NULL);
    proven_u8str_view_t many[2] = { at("w/a b%.txt"), at("w/dir") };
    proven_size_t done = 0;
    PROVEN_TEST_ASSERT(proven_fs_trash_many(g_heap, many, 2, NULL, &done) == PROVEN_OK && done == 2, "trash_many", NULL);
    PROVEN_TEST_ASSERT(there("xdg/Trash/files/a b%.txt.2") && there("xdg/Trash/info/a b%.txt.2.trashinfo") && there("xdg/Trash/files/dir"),
                       "the first is not overwritten", NULL);
    proven_u8str_view_t missing[1] = { at("w/none") };
    PROVEN_TEST_ASSERT(proven_fs_trash_many(g_heap, missing, 1, NULL, &done) == PROVEN_ERR_NOT_FOUND && done == 0, "a missing item", NULL);

    PROVEN_TEST_SECTION("the trash from a scope", "Verify a scoped item goes to the trash, and a scope without DELETE or a path outside is refused.", NULL);
    {
        PROVEN_TEST_ASSERT(proven_fs_write_file(g_heap, at("w/s.txt"), proven_mem_view_from_u8(sv("S"))) == PROVEN_OK, "write s", NULL);
        proven_result_scope_t sc = proven_fs_scope_open(g_heap, at("w"), proven_fs_policy_strict(PROVEN_FS_ALLOW_ALL));
        proven_result_scope_t ro = proven_fs_scope_open(g_heap, at("w"), proven_fs_policy_strict(PROVEN_FS_ALLOW_READ));
        PROVEN_TEST_ASSERT(sc.err == PROVEN_OK && ro.err == PROVEN_OK, "scopes open", NULL);
        proven_fs_deny_reason_t deny;
        PROVEN_TEST_ASSERT(proven_fs_scope_trash(g_heap, &ro.value, sv("s.txt"), NULL, &deny) == PROVEN_ERR_PERMISSION &&
                           deny.kind == PROVEN_FS_DENY_CAPABILITY && there("w/s.txt"), "no DELETE: refused, kept", NULL);
        PROVEN_TEST_ASSERT(proven_fs_scope_trash(g_heap, &sc.value, sv("../xdg"), NULL, &deny) == PROVEN_ERR_PERMISSION &&
                           deny.kind == PROVEN_FS_DENY_ESCAPE_OR_DOTDOT && there("xdg"), "outside: refused", NULL);
        proven_fs_op_record_t srec = {0};
        proven_fs_op_opts_t so = { .out_rec = &srec, .rec_alloc = g_heap };
        PROVEN_TEST_ASSERT(proven_fs_scope_trash(g_heap, &sc.value, sv("s.txt"), &so, &deny) == PROVEN_OK && !there("w/s.txt") &&
                           there("xdg/Trash/files/s.txt") && there("xdg/Trash/info/s.txt.trashinfo"), "a scoped item trashed", NULL);
        PROVEN_TEST_ASSERT(proven_u8str_view_eq(srec.src_path, sv("s.txt")) && srec.reversible, "its receipt", NULL);
        proven_fs_op_record_release(g_heap, &srec);
        proven_fs_scope_close(&sc.value);
        proven_fs_scope_close(&ro.value);
    }

    PROVEN_TEST_SECTION("no trash there", "Verify another file system, or no home, is UNSUPPORTED and the item stays.", NULL);
    {
        proven_fs_stat_t a, b;
        if (proven_fs_stat(g_heap, sv("/dev/shm"), &a) == PROVEN_OK && proven_fs_stat(g_heap, sv(g_root), &b) == PROVEN_OK && a.dev != b.dev) {
            char p[256];
            snprintf(p, sizeof p, "/dev/shm/proven_trash_test_%ld", (long)b.ino);
            if (proven_fs_write_file(g_heap, sv(p), proven_mem_view_from_u8(sv("X"))) == PROVEN_OK) {
                bool h2 = true;
                PROVEN_TEST_ASSERT(proven_fs_has_trash(g_heap, sv(p), &h2) == PROVEN_OK && !h2, "another file system: no trash", NULL);
                PROVEN_TEST_ASSERT(proven_fs_trash(g_heap, sv(p), NULL) == PROVEN_ERR_UNSUPPORTED, "UNSUPPORTED", NULL);
                proven_fs_stat_t st;
                PROVEN_TEST_ASSERT(proven_fs_stat(g_heap, sv(p), &st) == PROVEN_OK, "and the item is still there", NULL);
                (void)proven_fs_remove(g_heap, sv(p));
            }
        } else {
            PROVEN_TEST_INFO("no second file system at /dev/shm: cross-device refusal not exercised");
        }
        PROVEN_TEST_ASSERT(proven_fs_write_file(g_heap, at("w/keep"), proven_mem_view_from_u8(sv("K"))) == PROVEN_OK, "write keep", NULL);
        PROVEN_TEST_ASSERT(setenv("XDG_DATA_HOME", "relative/ignored", 1) == 0 && unsetenv("HOME") == 0, "no usable home", NULL);
        bool h3 = true;
        PROVEN_TEST_ASSERT(proven_fs_has_trash(g_heap, at("w/keep"), &h3) == PROVEN_OK && !h3, "no home: no trash", NULL);
        PROVEN_TEST_ASSERT(proven_fs_trash(g_heap, at("w/keep"), NULL) == PROVEN_ERR_UNSUPPORTED && there("w/keep"), "UNSUPPORTED, item kept", NULL);
    }
#endif

    o = (proven_fs_op_opts_t){ .flags = PROVEN_FS_OP_FORCE_READONLY };
    PROVEN_TEST_ASSERT(proven_fs_remove_tree(g_heap, sv(g_root), &o) == PROVEN_OK, "clean up", NULL);
    proven_u8str_destroy(g_heap, &tdir.value);
    PROVEN_TEST_PASS("fs trash ok");
    return 0;
}
