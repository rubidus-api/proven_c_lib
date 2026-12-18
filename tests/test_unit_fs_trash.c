/* SPDX-License-Identifier: MIT */
#include "proven.h"
#include "proven_test.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#if defined(_WIN32) || defined(_WIN64)
#include <windows.h>   /* ole32, to put the caller in a multithreaded apartment */
#else
#include <sys/stat.h>
#include <unistd.h>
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

#if defined(_WIN32) || defined(_WIN64)
/* No such file at `path` (absolute, maybe \\?\-prefixed, maybe past MAX_PATH): the system is asked
 * directly, so the answer does not depend on the library's own path handling under test. */
static bool gone(const char *path) {
    static wchar_t w[4400];
    size_t k = 0;
    if (strncmp(path, "\\\\?\\", 4) != 0) { w[0] = L'\\'; w[1] = L'\\'; w[2] = L'?'; w[3] = L'\\'; k = 4; }
    if (MultiByteToWideChar(CP_UTF8, 0, path, -1, w + k, (int)(4400 - k)) <= 0) return false;
    if (GetFileAttributesW(w) != INVALID_FILE_ATTRIBUTES) return false;
    const DWORD e = GetLastError();
    return e == ERROR_FILE_NOT_FOUND || e == ERROR_PATH_NOT_FOUND;
}
#endif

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

        /* proven_fs_trash_each (D-106 T4-b): batched, each item's result, going on past a failure */
        const char *names[] = { "e1.txt", "e2.txt", "e3.txt", "e4.txt", "e5.txt" };
        for (int i = 0; i < 5; ++i)
            PROVEN_TEST_ASSERT(proven_fs_write_file(g_heap, at(names[i]), proven_mem_view_from_u8(sv("E"))) == PROVEN_OK, "write e", NULL);
        PROVEN_TEST_ASSERT(proven_fs_mkdir(g_heap, at("ed")) == PROVEN_OK &&
                           proven_fs_write_file(g_heap, at("ed\\in.txt"), proven_mem_view_from_u8(sv("I"))) == PROVEN_OK, "a folder", NULL);
        static char eb[7][1024];   /* at() reuses its buffers: these outlive the checks below */
        const char *erel[7] = { "e1.txt", "e2.txt", "none.txt", "ed", "ed\\in.txt", "e3.txt", "e1.txt" };
        proven_u8str_view_t each[7];
        for (int i = 0; i < 7; ++i) { snprintf(eb[i], sizeof eb[i], "%s\\%s", g_root, erel[i]); each[i] = sv(eb[i]); }
        proven_err_t errs[7];
        proven_size_t edone = 99;
        proven_fs_op_record_t erec = {0};
        proven_fs_op_opts_t eo = { .out_rec = &erec, .rec_alloc = g_heap };
        PROVEN_TEST_ASSERT(proven_fs_trash_each(g_heap, each, 7, &eo, errs, &edone) == PROVEN_ERR_NOT_FOUND && edone == 4,
                           "trash_each: four went, the first failure returned", NULL);
        PROVEN_TEST_ASSERT(errs[0] == PROVEN_OK && errs[1] == PROVEN_OK && errs[2] == PROVEN_ERR_NOT_FOUND && errs[3] == PROVEN_OK &&
                           errs[4] == PROVEN_ERR_NOT_FOUND && errs[5] == PROVEN_OK && errs[6] == PROVEN_ERR_NOT_FOUND,
                           "each result: a missing one, one inside an earlier folder and a repeat NOT_FOUND", NULL);
        PROVEN_TEST_ASSERT(!there("e1.txt") && !there("e2.txt") && !there("e3.txt") && !there("ed"), "and they are gone", NULL);
        PROVEN_TEST_ASSERT(erec.items_affected == 4 && erec.err == PROVEN_ERR_NOT_FOUND && proven_u8str_view_eq(erec.src_path, each[2]),
                           "the receipt: the count and the first failing path", NULL);
        proven_fs_op_record_release(g_heap, &erec);
        {
            /* one held open with no sharing: refused, kept; the one after it still goes */
            proven_u8str_view_t e4 = at("e4.txt");
            wchar_t w4[1024];
            int wn = MultiByteToWideChar(CP_UTF8, 0, (const char *)e4.ptr, (int)e4.size, w4, 1023);
            w4[wn > 0 ? wn : 0] = 0;
            HANDLE h = CreateFileW(w4, GENERIC_READ, 0, NULL, OPEN_EXISTING, 0, NULL);
            PROVEN_TEST_ASSERT(h != INVALID_HANDLE_VALUE, "e4 held open", NULL);
            proven_u8str_view_t two[2] = { e4, at("e5.txt") };
            PROVEN_TEST_ASSERT(proven_fs_trash_each(g_heap, two, 2, NULL, errs, &edone) != PROVEN_OK && edone == 1 &&
                               errs[0] != PROVEN_OK && errs[1] == PROVEN_OK && there("e4.txt") && !there("e5.txt"),
                               "a held item refused and kept, the next one trashed", NULL);
            CloseHandle(h);
            PROVEN_TEST_ASSERT(proven_fs_remove(g_heap, at("e4.txt")) == PROVEN_OK, "e4 removed", NULL);
        }
        PROVEN_TEST_ASSERT(proven_fs_trash_each(g_heap, each, 1, NULL, NULL, NULL) == PROVEN_ERR_INVALID_ARG, "no errs: INVALID_ARG", NULL);
        PROVEN_TEST_ASSERT(proven_fs_trash_each(g_heap, NULL, 0, NULL, NULL, &edone) == PROVEN_OK && edone == 0, "nothing: OK", NULL);

        /* paths the shell cannot take as they are (D-106 T3-a): long, a trailing dot, a trailing space */
        {
            char deep[1200];
            int dn = snprintf(deep, sizeof deep, "%s\\L", g_root);
            PROVEN_TEST_ASSERT(proven_fs_mkdir(g_heap, sv(deep)) == PROVEN_OK, "mkdir L", NULL);
            for (int i = 0; i < 6; ++i) {
                dn += snprintf(deep + dn, sizeof deep - (size_t)dn, "\\%s", "a_fifty_character_folder_name_for_a_long_path_test");
                PROVEN_TEST_ASSERT(proven_fs_mkdir(g_heap, sv(deep)) == PROVEN_OK, "mkdir a level", deep);
            }
            PROVEN_TEST_ASSERT(dn > 300, "past MAX_PATH", NULL);
            char item[1300];
            snprintf(item, sizeof item, "%s\\long.txt", deep);
            PROVEN_TEST_ASSERT(proven_fs_write_file(g_heap, sv(item), proven_mem_view_from_u8(sv("LONG"))) == PROVEN_OK, "a long-path file", NULL);
            PROVEN_TEST_ASSERT(proven_fs_has_trash(g_heap, sv(item), &bin) == PROVEN_OK && bin, "it has a bin", NULL);
            PROVEN_TEST_ASSERT(proven_fs_trash(g_heap, sv(item), NULL) == PROVEN_OK && gone(item),
                               "a path past MAX_PATH recycled", item);
            PROVEN_TEST_ASSERT(!there("L\\long.txt") && !there("long.txt"), "nothing left where it was staged", NULL);
            /* Deep enough that the 8.3 form, too, is MAX_PATH or longer: the staging rename must run. */
            {
                static char deeper[4096];
                int en = snprintf(deeper, sizeof deeper, "%s", deep);
                for (int i = 0; i < 30; ++i) {
                    en += snprintf(deeper + en, sizeof deeper - (size_t)en, "\\%s", "a_fifty_character_folder_name_for_a_long_path_test");
                    PROVEN_TEST_ASSERT(proven_fs_mkdir(g_heap, sv(deeper)) == PROVEN_OK, "mkdir a deeper level", NULL);
                }
                static char item2[4200];
                snprintf(item2, sizeof item2, "%s\\deep.txt", deeper);
                PROVEN_TEST_ASSERT(proven_fs_write_file(g_heap, sv(item2), proven_mem_view_from_u8(sv("DEEP"))) == PROVEN_OK, "a deeper file", NULL);
                static wchar_t wl[4300], ws[4300];
                wl[0] = L'\\'; wl[1] = L'\\'; wl[2] = L'?'; wl[3] = L'\\';
                int wn = MultiByteToWideChar(CP_UTF8, 0, item2, -1, wl + 4, 4290);
                DWORD sn = wn > 0 ? GetShortPathNameW(wl, ws, 4300) : 0;
                char info[160];
                snprintf(info, sizeof info, "the deeper path: %d bytes, its 8.3 form %lu units (%s)", en + 9, (unsigned long)sn,
                         sn >= 4 + MAX_PATH || sn == 0 ? "the staging rename runs" : "the 8.3 form is used");
                printf("[PROVEN][TEST][INFO] %s\n", info);
                /* The scoped form never renames for the shell (a rename by path could leave the scope):
                 * past MAX_PATH even in its 8.3 form, it is UNSUPPORTED and the item stays. */
                if (sn == 0 || sn >= 4 + MAX_PATH) {
                    proven_result_scope_t sc = proven_fs_scope_open(g_heap, sv(g_root), proven_fs_policy_strict(PROVEN_FS_ALLOW_ALL));
                    PROVEN_TEST_ASSERT(sc.err == PROVEN_OK, "a scope at the test folder", NULL);
                    const char *rel = item2 + strlen(g_root) + 1;
                    proven_fs_deny_reason_t deny;
                    PROVEN_TEST_ASSERT(proven_fs_scope_trash(g_heap, &sc.value, sv(rel), NULL, &deny) == PROVEN_ERR_UNSUPPORTED && !gone(item2),
                                       "scoped: no 8.3 form the shell takes - UNSUPPORTED, kept, nothing renamed", NULL);
                    proven_fs_scope_close(&sc.value);
                }
                PROVEN_TEST_ASSERT(proven_fs_trash(g_heap, sv(item2), NULL) == PROVEN_OK && gone(item2),
                                   "a path whose 8.3 form is past MAX_PATH too recycled", NULL);
                PROVEN_TEST_ASSERT(!there("L\\deep.txt") && !there("deep.txt"), "nothing left where the deeper one was staged", NULL);
            }
            char lit[1300];
            snprintf(lit, sizeof lit, "\\\\?\\%s\\dot.", g_root);
            PROVEN_TEST_ASSERT(proven_fs_write_file(g_heap, sv(lit), proven_mem_view_from_u8(sv("DOT"))) == PROVEN_OK, "a name ending in a dot", lit);
            PROVEN_TEST_ASSERT(proven_fs_trash(g_heap, sv(lit), NULL) == PROVEN_OK && gone(lit),
                               "a trailing dot recycled", lit);
            char sp[1300];
            snprintf(sp, sizeof sp, "\\\\?\\%s\\space ", g_root);
            char pl[1300];
            snprintf(pl, sizeof pl, "%s\\plain2.txt", g_root);
            PROVEN_TEST_ASSERT(proven_fs_write_file(g_heap, sv(sp), proven_mem_view_from_u8(sv("SP"))) == PROVEN_OK &&
                               proven_fs_write_file(g_heap, sv(pl), proven_mem_view_from_u8(sv("P"))) == PROVEN_OK, "a trailing space, and a plain one", NULL);
            proven_u8str_view_t mix[2] = { sv(sp), sv(pl) };
            PROVEN_TEST_ASSERT(proven_fs_trash_each(g_heap, mix, 2, NULL, errs, &edone) == PROVEN_OK && edone == 2 &&
                               gone(sp) && !there("plain2.txt"),
                               "trash_each: the literal one alone, the plain one batched", NULL);
            snprintf(lit, sizeof lit, "%s\\f.txt:stream", g_root);
            PROVEN_TEST_ASSERT(proven_fs_write_file(g_heap, at("f2.txt"), proven_mem_view_from_u8(sv("F"))) == PROVEN_OK, "f2", NULL);
            snprintf(lit, sizeof lit, "%s\\f2.txt:ads", g_root);
            PROVEN_TEST_ASSERT(proven_fs_trash(g_heap, sv(lit), NULL) == PROVEN_ERR_UNSUPPORTED && there("f2.txt"), "a stream: UNSUPPORTED, file kept", NULL);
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
    {
        PROVEN_TEST_ASSERT(proven_fs_write_file(g_heap, at("w/e1"), proven_mem_view_from_u8(sv("1"))) == PROVEN_OK &&
                           proven_fs_write_file(g_heap, at("w/e2"), proven_mem_view_from_u8(sv("2"))) == PROVEN_OK, "two items", NULL);
        proven_u8str_view_t each[4] = { at("w/e1"), at("w/none"), at("w/e2"), at("w/e1") };
        proven_err_t errs[4];
        proven_fs_op_record_t erec = {0};
        proven_fs_op_opts_t eo = { .out_rec = &erec, .rec_alloc = g_heap };
        PROVEN_TEST_ASSERT(proven_fs_trash_each(g_heap, each, 4, &eo, errs, &done) == PROVEN_ERR_NOT_FOUND && done == 2,
                           "trash_each goes on past a failure", NULL);
        PROVEN_TEST_ASSERT(errs[0] == PROVEN_OK && errs[1] == PROVEN_ERR_NOT_FOUND && errs[2] == PROVEN_OK && errs[3] == PROVEN_ERR_NOT_FOUND &&
                           there("xdg/Trash/files/e1") && there("xdg/Trash/files/e2"), "each item's result", NULL);
        PROVEN_TEST_ASSERT(erec.items_affected == 2 && proven_u8str_view_eq(erec.src_path, each[1]) && erec.backup_or_trash_path.size == 0,
                           "the receipt: the count and the first failing path", NULL);
        proven_fs_op_record_release(g_heap, &erec);
        PROVEN_TEST_ASSERT(proven_fs_trash_each(g_heap, each, 1, NULL, NULL, NULL) == PROVEN_ERR_INVALID_ARG, "no errs: INVALID_ARG", NULL);
        PROVEN_TEST_ASSERT(proven_fs_trash_each(g_heap, NULL, 0, NULL, NULL, &done) == PROVEN_OK && done == 0, "nothing: OK", NULL);
    }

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

    PROVEN_TEST_SECTION("the trash at a mount point", "Verify an item on another file system goes to $topdir/.Trash-$uid (owner-only, Path= relative) or to a sticky $topdir/.Trash/$uid, a directory gets its directorysizes line, and a trash that is not the caller's own is refused with the item kept.", NULL);
    {
        proven_fs_stat_t a, b;
        char uid[32], tdash[96], p[256], pd[300], q[512];
        snprintf(uid, sizeof uid, "%lu", (unsigned long)geteuid());
        snprintf(tdash, sizeof tdash, "/dev/shm/.Trash-%s", uid);
        struct stat lst;
        const bool spare = lstat("/dev/shm/.Trash", &lst) != 0 && lstat(tdash, &lst) != 0;   /* nobody's trash there yet */
        if (proven_fs_stat(g_heap, sv("/dev/shm"), &a) == PROVEN_OK && proven_fs_stat(g_heap, sv(g_root), &b) == PROVEN_OK &&
            a.dev != b.dev && spare) {
            snprintf(p, sizeof p, "/dev/shm/proven_trash_test_%ld", (long)b.ino);
            snprintf(pd, sizeof pd, "%s_d", p);
            const char *leaf = p + 9;
            PROVEN_TEST_ASSERT(proven_fs_write_file(g_heap, sv(p), proven_mem_view_from_u8(sv("X"))) == PROVEN_OK, "an item on /dev/shm", NULL);
            bool h2 = false;
            PROVEN_TEST_ASSERT(proven_fs_has_trash(g_heap, sv(p), &h2) == PROVEN_OK && h2, "has_trash: the $topdir trash can be made", NULL);
            PROVEN_TEST_ASSERT(lstat(tdash, &lst) != 0, "has_trash made nothing", NULL);
            proven_fs_op_record_t trec = {0};
            proven_fs_op_opts_t to = { .out_rec = &trec, .rec_alloc = g_heap };
            PROVEN_TEST_ASSERT(proven_fs_trash(g_heap, sv(p), &to) == PROVEN_OK && lstat(p, &lst) != 0, "trashed at its mount point", NULL);
            snprintf(q, sizeof q, "%s/files/%s", tdash, leaf);
            PROVEN_TEST_ASSERT(lstat(q, &lst) == 0, "in $topdir/.Trash-$uid/files", q);
            PROVEN_TEST_ASSERT(proven_u8str_view_eq(trec.backup_or_trash_path, sv(q)), "the receipt names it", NULL);
            proven_fs_op_record_release(g_heap, &trec);
            PROVEN_TEST_ASSERT(lstat(tdash, &lst) == 0 && S_ISDIR(lst.st_mode) && (lst.st_mode & 077) == 0 && lst.st_uid == geteuid(),
                               ".Trash-$uid is the caller's, owner-only", NULL);
            snprintf(q, sizeof q, "%s/info/%s.trashinfo", tdash, leaf);
            {
                proven_result_u8str_t info = proven_fs_read_all_u8str(g_heap, sv(q));
                PROVEN_TEST_ASSERT(info.err == PROVEN_OK, "its info", q);
                char want[300];
                snprintf(want, sizeof want, "[Trash Info]\nPath=%s\n", leaf);
                proven_u8str_view_t iv = proven_u8str_as_view(&info.value);
                PROVEN_TEST_ASSERT(iv.size > strlen(want) && memcmp(iv.ptr, want, strlen(want)) == 0, "Path= relative to $topdir", want);
                proven_u8str_destroy(g_heap, &info.value);
            }

            PROVEN_TEST_ASSERT(proven_fs_mkdir(g_heap, sv(pd)) == PROVEN_OK, "a directory on /dev/shm", NULL);
            snprintf(q, sizeof q, "%s/inner", pd);
            char big[5000];
            memset(big, 'z', sizeof big);
            PROVEN_TEST_ASSERT(proven_fs_write_file(g_heap, sv(q), (proven_mem_view_t){ .ptr = (const proven_byte_t *)big, .size = sizeof big }) == PROVEN_OK, "with a file", NULL);
            PROVEN_TEST_ASSERT(proven_fs_trash(g_heap, sv(pd), NULL) == PROVEN_OK, "the directory trashed", NULL);
            snprintf(q, sizeof q, "%s/directorysizes", tdash);
            {
                proven_result_u8str_t ds = proven_fs_read_all_u8str(g_heap, sv(q));
                PROVEN_TEST_ASSERT(ds.err == PROVEN_OK, "directorysizes written", NULL);
                char line[600] = {0};
                proven_u8str_view_t dv = proven_u8str_as_view(&ds.value);
                if (dv.size < sizeof line) memcpy(line, dv.ptr, dv.size);
                proven_u8str_destroy(g_heap, &ds.value);
                unsigned long long size = 0, mt = 0;
                char name[300] = {0};
                PROVEN_TEST_ASSERT(sscanf(line, "%llu %llu %299s", &size, &mt, name) == 3, "one line: size mtime name", line);
                PROVEN_TEST_ASSERT(size >= sizeof big && mt > 0 && strcmp(name, leaf + 0) != 0 && strstr(name, "_d") != NULL &&
                                   strchr(line, '\n') == line + strlen(line) - 1, "the directory's on-disk size and its .trashinfo's mtime", line);
            }
            snprintf(q, sizeof q, "%s/files/%s_d", tdash, leaf);
            PROVEN_TEST_ASSERT(lstat(q, &lst) == 0 && S_ISDIR(lst.st_mode), "the directory in files/", q);

            /* a .Trash-$uid others can enter is not the caller's own: refused, the item kept */
            PROVEN_TEST_ASSERT(chmod(tdash, 0755) == 0, "chmod .Trash-$uid 0755", NULL);
            PROVEN_TEST_ASSERT(proven_fs_write_file(g_heap, sv(p), proven_mem_view_from_u8(sv("Y"))) == PROVEN_OK, "a new item", NULL);
            h2 = true;
            PROVEN_TEST_ASSERT(proven_fs_has_trash(g_heap, sv(p), &h2) == PROVEN_OK && !h2, "not owner-only: no trash", NULL);
            PROVEN_TEST_ASSERT(proven_fs_trash(g_heap, sv(p), NULL) == PROVEN_ERR_UNSUPPORTED && lstat(p, &lst) == 0, "UNSUPPORTED, item kept", NULL);
            PROVEN_TEST_ASSERT(chmod(tdash, 0700) == 0, "chmod back", NULL);

            /* an admin's sticky .Trash takes it, in $uid */
            PROVEN_TEST_ASSERT(mkdir("/dev/shm/.Trash", 0777) == 0 && chmod("/dev/shm/.Trash", 01777) == 0, "a sticky .Trash", NULL);
            PROVEN_TEST_ASSERT(proven_fs_trash(g_heap, sv(p), NULL) == PROVEN_OK && lstat(p, &lst) != 0, "trashed", NULL);
            snprintf(q, sizeof q, "/dev/shm/.Trash/%s/files/%s", uid, leaf);
            PROVEN_TEST_ASSERT(lstat(q, &lst) == 0, "in $topdir/.Trash/$uid/files", q);
            snprintf(q, sizeof q, "/dev/shm/.Trash/%s", uid);
            PROVEN_TEST_ASSERT(lstat(q, &lst) == 0 && (lst.st_mode & 077) == 0, "$uid made owner-only", q);
            /* without the sticky bit it is not used: .Trash-$uid instead */
            PROVEN_TEST_ASSERT(chmod("/dev/shm/.Trash", 0777) == 0, "sticky bit off", NULL);
            PROVEN_TEST_ASSERT(proven_fs_write_file(g_heap, sv(p), proven_mem_view_from_u8(sv("Z"))) == PROVEN_OK, "another item", NULL);
            PROVEN_TEST_ASSERT(proven_fs_trash(g_heap, sv(p), NULL) == PROVEN_OK, "trashed", NULL);
            snprintf(q, sizeof q, "%s/files/%s.2", tdash, leaf);
            PROVEN_TEST_ASSERT(lstat(q, &lst) == 0, "no sticky bit: into .Trash-$uid", q);
            /* a link named .Trash is not used either */
            proven_fs_op_opts_t fo = { .flags = PROVEN_FS_OP_FORCE_READONLY };
            PROVEN_TEST_ASSERT(proven_fs_remove_tree(g_heap, sv("/dev/shm/.Trash"), &fo) == PROVEN_OK, "the admin trash gone", NULL);
            snprintf(q, sizeof q, "%s_link_target", p);
            PROVEN_TEST_ASSERT(mkdir(q, 01777) == 0 && chmod(q, 01777) == 0 && symlink(q, "/dev/shm/.Trash") == 0, ".Trash a link to a sticky directory", NULL);
            PROVEN_TEST_ASSERT(proven_fs_write_file(g_heap, sv(p), proven_mem_view_from_u8(sv("L"))) == PROVEN_OK, "a third item", NULL);
            PROVEN_TEST_ASSERT(proven_fs_trash(g_heap, sv(p), NULL) == PROVEN_OK, "trashed", NULL);
            char q2[600];
            snprintf(q2, sizeof q2, "%s/files/%s.3", tdash, leaf);
            PROVEN_TEST_ASSERT(lstat(q2, &lst) == 0, "a link: into .Trash-$uid", q2);
            snprintf(q2, sizeof q2, "%s/%s", q, uid);
            PROVEN_TEST_ASSERT(lstat(q2, &lst) != 0, "nothing made through the link", q2);
            PROVEN_TEST_ASSERT(unlink("/dev/shm/.Trash") == 0 && rmdir(q) == 0, "the link gone", NULL);
            PROVEN_TEST_ASSERT(proven_fs_remove_tree(g_heap, sv(tdash), &fo) == PROVEN_OK, ".Trash-$uid gone", NULL);
        } else {
            PROVEN_TEST_INFO("no second file system at /dev/shm, or a trash already there: the $topdir trash not exercised");
        }
    }

    PROVEN_TEST_SECTION("no home", "Verify no usable home is UNSUPPORTED and the item stays.", NULL);
    {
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
