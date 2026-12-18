/* SPDX-License-Identifier: MIT */
#include "proven.h"
#include "proven_test.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(_WIN32) || defined(_WIN64)
#define T_WIN 1
#include <windows.h>   /* an alternate data stream, which proven's paths do not name */
#else
#define T_WIN 0
#include <sys/stat.h>   /* mkfifo: a file no copy can carry */
#endif

static proven_allocator_t g_heap;
static char g_root[512];

static proven_u8str_view_t sv(const char *s) {
    return (proven_u8str_view_t){ .ptr = (const proven_byte_t *)s, .size = strlen(s) };
}

/* Up to eight paths alive at once, each in its own buffer. */
static proven_u8str_view_t at(const char *rel) {
    static char bufs[8][1024];
    static int next;
    char *b = bufs[next++ & 7];
    snprintf(b, 1024, "%s/%s", g_root, rel);
    return sv(b);
}

static bool put(const char *rel, const char *text) {
    return proven_fs_write_file(g_heap, at(rel), proven_mem_view_from_u8(sv(text))) == PROVEN_OK;
}

static bool has(const char *rel, const char *text) {
    proven_result_u8str_t r = proven_fs_read_all_u8str(g_heap, at(rel));
    if (r.err != PROVEN_OK) return false;
    bool ok = proven_u8str_view_eq(proven_u8str_as_view(&r.value), sv(text));
    proven_u8str_destroy(g_heap, &r.value);
    return ok;
}

static bool exists(const char *rel) {
    /* not following a link: a dangling link exists too */
    char dir[1024];
    snprintf(dir, sizeof dir, "%s/%s", g_root, rel);
    char *slash = strrchr(dir, '/');
    *slash = '\0';
    proven_result_dirh_t p = proven_fs_dirh_open(g_heap, sv(dir));
    if (p.err != PROVEN_OK) return false;
    proven_fs_stat_t st;
    bool ok = proven_fs_stat_at(p.value, sv(slash + 1), &st) == PROVEN_OK;
    proven_fs_dirh_close(p.value);
    return ok;
}

/* Whether a directory holds a staging leftover. */
static bool has_staging(const char *rel) {
    proven_result_array_t r = proven_fs_list(g_heap, at(rel));
    if (r.err != PROVEN_OK) return true;
    bool found = false;
    for (proven_size_t i = 0; i < r.value.len; ++i) {
        const proven_u8str_t *s = (const proven_u8str_t *)proven_array_get(&r.value, i);
        if (s && proven_fs_is_staging_name(proven_u8str_as_view(s))) found = true;
    }
    proven_fs_list_destroy(g_heap, &r.value);
    return found;
}

static bool cancel_after_first(void *ctx, proven_u64 done, proven_u64 total) {
    (void)total;
    int *calls = (int *)ctx;
    ++*calls;
    return done < 1024u * 1024u;
}

typedef struct { int calls; proven_u64 done, total; } last_t;

static bool remember_last(void *ctx, proven_u64 done, proven_u64 total) {
    last_t *l = (last_t *)ctx;
    ++l->calls;
    l->done = done;
    l->total = total;
    return true;
}

#if T_WIN
/* Write or read the stream `stream` of the file `rel` (Windows only). */
static bool stream_io(const char *rel, const char *stream, char *text, DWORD cap, bool write) {
    char path[1200];
    snprintf(path, sizeof path, "%s/%s:%s", g_root, rel, stream);
    wchar_t w[1200];
    if (MultiByteToWideChar(CP_UTF8, 0, path, -1, w, 1200) <= 0) return false;
    HANDLE h = CreateFileW(w, write ? GENERIC_WRITE : GENERIC_READ, FILE_SHARE_READ, NULL,
                           write ? CREATE_ALWAYS : OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD n = 0;
    BOOL ok = write ? WriteFile(h, text, (DWORD)strlen(text), &n, NULL) : ReadFile(h, text, cap - 1, &n, NULL);
    CloseHandle(h);
    if (ok && !write) text[n] = 0;
    return ok != 0;
}
#endif

int main(void) {
    g_heap = proven_heap_allocator();

    PROVEN_TEST_SUITE("safe file operations and operation receipts (fs_ops.h)",
        "Verify free names, staged copies with clash policies and cancel, tree copy and removal that never follow links, moves, replace keeping a backup, and the receipt log line.",
        "Inspect fs/src/fs_ops.c. Link sub-checks are skipped where the host refuses to create symbolic links.");

    proven_result_u8str_t usual = proven_fs_temp_dir(g_heap);
    PROVEN_TEST_ASSERT(usual.err == PROVEN_OK, "temp base ok", NULL);
    proven_result_u8str_t tdir = proven_fs_temp_dir_create(g_heap, proven_u8str_as_view(&usual.value), sv("test_fs_ops_"));
    proven_u8str_destroy(g_heap, &usual.value);
    PROVEN_TEST_ASSERT(tdir.err == PROVEN_OK, "temp dir ok", NULL);
    proven_u8str_view_t rv = proven_u8str_as_view(&tdir.value);
    PROVEN_TEST_ASSERT(rv.size < sizeof g_root, "temp path fits", NULL);
    memcpy(g_root, rv.ptr, rv.size);
    g_root[rv.size] = '\0';
    for (char *c = g_root; *c; ++c) if (*c == '\\') *c = '/';

    bool links = proven_fs_symlink(g_heap, sv("nowhere"), at("probe_link")) == PROVEN_OK;
    if (links) (void)proven_fs_remove(g_heap, at("probe_link"));

    /* ------------------------------------------------------------------ */
    PROVEN_TEST_SECTION("free names", "Verify the name itself when free, then <stem> (n)<ext>; dotfiles keep their name whole.", NULL);
    PROVEN_TEST_ASSERT(put("a.txt", "A"), "write a.txt", NULL);
    PROVEN_TEST_ASSERT(put(".rc", "R"), "write .rc", NULL);
    proven_result_u8str_t fn = proven_fs_free_name(g_heap, sv(g_root), sv("new.txt"));
    PROVEN_TEST_ASSERT(fn.err == PROVEN_OK && proven_u8str_view_eq(proven_u8str_as_view(&fn.value), sv("new.txt")), "a free name is itself", NULL);
    proven_u8str_destroy(g_heap, &fn.value);
    fn = proven_fs_free_name(g_heap, sv(g_root), sv("a.txt"));
    PROVEN_TEST_ASSERT(fn.err == PROVEN_OK && proven_u8str_view_eq(proven_u8str_as_view(&fn.value), sv("a (2).txt")), "a taken name gets (2)", NULL);
    proven_u8str_destroy(g_heap, &fn.value);
    PROVEN_TEST_ASSERT(put("a (2).txt", "A2"), "write a (2).txt", NULL);
    fn = proven_fs_free_name(g_heap, sv(g_root), sv("a.txt"));
    PROVEN_TEST_ASSERT(fn.err == PROVEN_OK && proven_u8str_view_eq(proven_u8str_as_view(&fn.value), sv("a (3).txt")), "then (3)", NULL);
    proven_u8str_destroy(g_heap, &fn.value);
    fn = proven_fs_free_name(g_heap, sv(g_root), sv(".rc"));
    PROVEN_TEST_ASSERT(fn.err == PROVEN_OK && proven_u8str_view_eq(proven_u8str_as_view(&fn.value), sv(".rc (2)")), "a dotfile has no extension", NULL);
    proven_u8str_destroy(g_heap, &fn.value);
    fn = proven_fs_free_name(g_heap, sv(g_root), sv("a/b"));
    PROVEN_TEST_ASSERT(fn.err == PROVEN_ERR_INVALID_ARG, "a name with a separator is refused", NULL);

    /* ------------------------------------------------------------------ */
    PROVEN_TEST_SECTION("the receipt log line", "Verify the fields, escaping, a too-small buffer and append_log.", NULL);
    {
        proven_fs_op_record_t r = {0};
        r.op = PROVEN_FS_OP_MOVE;
        r.inverse_op = PROVEN_FS_OP_MOVE;
        r.reversible = true;
        r.timestamp_ns = 1000000000;
        r.src_path = sv("a \"q\"\n\x01");
        static const proven_byte_t bad[] = { 'x', 0xFF, 'y' };
        r.dst_path = (proven_u8str_view_t){ .ptr = bad, .size = 3 };
        r.src_id = (proven_fs_obj_id_t){ .volume_id = 0x10, .file_id_hi = 0, .file_id_lo = 0xab };
        r.bytes_transferred = 42;
        r.prev_perms = 0644;
        char line[512];
        proven_size_t len = 0;
        PROVEN_TEST_ASSERT(proven_fs_op_record_format(&r, (proven_byte_t *)line, sizeof line - 1, &len) == PROVEN_OK, "format ok", NULL);
        line[len] = '\0';
        PROVEN_TEST_ASSERT(strncmp(line, "1970-01-01T00:00:01.000000000Z op=move result=PROVEN_OK reversible=1 inverse=move cross_volume=0 ", 97) == 0,
                           "time, kind, result, reversible, inverse", line);
        PROVEN_TEST_ASSERT(strstr(line, " src=\"a \\\"q\\\"\\n\\x01\" ") != NULL, "quotes, newline and control bytes escaped", line);
        PROVEN_TEST_ASSERT(strstr(line, " dst=\"x\\xffy\" ") != NULL, "a byte that is not UTF-8 is escaped", line);
        PROVEN_TEST_ASSERT(strstr(line, " src_id=10:0:ab ") != NULL && strstr(line, " bytes=42 ") != NULL, "ids and counts", line);
        PROVEN_TEST_ASSERT(strstr(line, " prev_perms=0644 prev_attrs=0x0") != NULL, "prior mode in octal", line);
        PROVEN_TEST_ASSERT(strchr(line, '\n') == NULL, "one line", NULL);
        proven_size_t need = 0;
        PROVEN_TEST_ASSERT(proven_fs_op_record_format(&r, (proven_byte_t *)line, 10, &need) == PROVEN_ERR_OUT_OF_BOUNDS && need == len,
                           "too small: OUT_OF_BOUNDS and the length needed", NULL);
        proven_result_u8str_t log = proven_u8str_create(g_heap, 0);
        PROVEN_TEST_ASSERT(log.err == PROVEN_OK, "log string", NULL);
        PROVEN_TEST_ASSERT(proven_fs_op_record_append_log(g_heap, &log.value, &r) == PROVEN_OK &&
                           proven_fs_op_record_append_log(g_heap, &log.value, &r) == PROVEN_OK, "append twice", NULL);
        PROVEN_TEST_ASSERT(proven_u8str_as_view(&log.value).size == 2 * (len + 1), "two lines, each ending in a newline", NULL);
        proven_u8str_destroy(g_heap, &log.value);
    }

    /* ------------------------------------------------------------------ */
    PROVEN_TEST_SECTION("copy_file", "Verify a staged copy with mode and time, every clash policy, read-only protection, self and alias refusal, and cancel.", NULL);
    PROVEN_TEST_ASSERT(proven_fs_mkdir(g_heap, at("c")) == PROVEN_OK, "mkdir c", NULL);
    PROVEN_TEST_ASSERT(put("c/src.txt", "SOURCE"), "write src", NULL);
    if (!T_WIN) PROVEN_TEST_ASSERT(proven_fs_chmod(g_heap, at("c/src.txt"), (proven_fs_perms_t)0640) == PROVEN_OK, "chmod src 0640", NULL);
    proven_fs_op_record_t rec = {0};
    proven_fs_op_opts_t o = { .out_rec = &rec, .rec_alloc = g_heap };
    PROVEN_TEST_ASSERT(proven_fs_copy_file(g_heap, at("c/src.txt"), at("c/dst.txt"), &o) == PROVEN_OK, "copy to a new name", NULL);
    PROVEN_TEST_ASSERT(has("c/dst.txt", "SOURCE"), "bytes copied", NULL);
    PROVEN_TEST_ASSERT(rec.err == PROVEN_OK && rec.op == PROVEN_FS_OP_COPY_FILE && rec.reversible &&
                       rec.inverse_op == PROVEN_FS_OP_REMOVE_TREE && rec.bytes_transferred == 6 && rec.items_affected == 1,
                       "receipt: reversible by removal, 6 bytes", NULL);
    proven_fs_op_record_release(g_heap, &rec);
    {
        proven_fs_stat_t a, b;
        PROVEN_TEST_ASSERT(proven_fs_stat(g_heap, at("c/src.txt"), &a) == PROVEN_OK && proven_fs_stat(g_heap, at("c/dst.txt"), &b) == PROVEN_OK,
                           "stat both", NULL);
        PROVEN_TEST_ASSERT(a.modified_at == b.modified_at, "modification time kept", NULL);
        if (!T_WIN) PROVEN_TEST_ASSERT(b.perms == 0640, "mode kept", NULL);
    }
    PROVEN_TEST_ASSERT(!has_staging("c"), "no staging file left", NULL);

    PROVEN_TEST_ASSERT(put("c/dst.txt", "OLD"), "reset dst", NULL);
    PROVEN_TEST_ASSERT(proven_fs_copy_file(g_heap, at("c/src.txt"), at("c/dst.txt"), NULL) == PROVEN_ERR_EXISTS && has("c/dst.txt", "OLD"),
                       "CLASH_FAIL: EXISTS, dst untouched", NULL);
    o = (proven_fs_op_opts_t){ .clash = PROVEN_FS_CLASH_SKIP, .out_rec = &rec, .rec_alloc = g_heap };
    PROVEN_TEST_ASSERT(proven_fs_copy_file(g_heap, at("c/src.txt"), at("c/dst.txt"), &o) == PROVEN_OK && has("c/dst.txt", "OLD") &&
                       rec.items_skipped == 1 && rec.items_affected == 0, "CLASH_SKIP: OK, skipped, untouched", NULL);
    proven_fs_op_record_release(g_heap, &rec);
    o = (proven_fs_op_opts_t){ .clash = PROVEN_FS_CLASH_OVERWRITE, .out_rec = &rec, .rec_alloc = g_heap };
    PROVEN_TEST_ASSERT(proven_fs_copy_file(g_heap, at("c/src.txt"), at("c/dst.txt"), &o) == PROVEN_OK && has("c/dst.txt", "SOURCE") &&
                       !rec.reversible, "CLASH_OVERWRITE: replaced, not reversible", NULL);
    proven_fs_op_record_release(g_heap, &rec);

    PROVEN_TEST_ASSERT(put("c/ro.txt", "PROTECTED"), "write ro", NULL);
    PROVEN_TEST_ASSERT(proven_fs_chmod(g_heap, at("c/ro.txt"), (proven_fs_perms_t)0444) == PROVEN_OK, "make ro read-only", NULL);
    o = (proven_fs_op_opts_t){ .clash = PROVEN_FS_CLASH_OVERWRITE };
    PROVEN_TEST_ASSERT(proven_fs_copy_file(g_heap, at("c/src.txt"), at("c/ro.txt"), &o) == PROVEN_ERR_PERMISSION && has("c/ro.txt", "PROTECTED"),
                       "a read-only destination is refused", NULL);
    o.flags = PROVEN_FS_OP_OVERWRITE_READONLY;
    PROVEN_TEST_ASSERT(proven_fs_copy_file(g_heap, at("c/src.txt"), at("c/ro.txt"), &o) == PROVEN_OK && has("c/ro.txt", "SOURCE"),
                       "... and replaced with OVERWRITE_READONLY", NULL);

    o = (proven_fs_op_opts_t){ .clash = PROVEN_FS_CLASH_RENAME_FREE, .out_rec = &rec, .rec_alloc = g_heap };
    PROVEN_TEST_ASSERT(proven_fs_copy_file(g_heap, at("c/src.txt"), at("c/dst.txt"), &o) == PROVEN_OK && has("c/dst (2).txt", "SOURCE"),
                       "CLASH_RENAME_FREE: copied to dst (2).txt", NULL);
    PROVEN_TEST_ASSERT(rec.dst_path.size >= 11 && memcmp(rec.dst_path.ptr + rec.dst_path.size - 11, "dst (2).txt", 11) == 0,
                       "receipt names the name used", NULL);
    proven_fs_op_record_release(g_heap, &rec);

    o = (proven_fs_op_opts_t){ .clash = PROVEN_FS_CLASH_OVERWRITE };
    PROVEN_TEST_ASSERT(proven_fs_copy_file(g_heap, at("c/src.txt"), at("c/src.txt"), &o) == PROVEN_ERR_INVALID_ARG && has("c/src.txt", "SOURCE"),
                       "a file onto itself: INVALID_ARG, intact", NULL);
    o = (proven_fs_op_opts_t){ .clash = PROVEN_FS_CLASH_RENAME_FREE };
    PROVEN_TEST_ASSERT(proven_fs_copy_file(g_heap, at("c/src.txt"), at("c/src.txt"), &o) == PROVEN_OK && has("c/src.txt", "SOURCE") &&
                       has("c/src (2).txt", "SOURCE"), "onto itself with RENAME_FREE: a copy beside it", NULL);
    (void)proven_fs_remove(g_heap, at("c/src (2).txt"));
    o = (proven_fs_op_opts_t){ .clash = PROVEN_FS_CLASH_OVERWRITE };
    if (proven_fs_link(g_heap, at("c/src.txt"), at("c/alias.txt")) == PROVEN_OK) {
        PROVEN_TEST_ASSERT(proven_fs_copy_file(g_heap, at("c/src.txt"), at("c/alias.txt"), &o) == PROVEN_ERR_INVALID_ARG && has("c/src.txt", "SOURCE"),
                           "onto its own hard link: INVALID_ARG, intact", NULL);
        (void)proven_fs_remove(g_heap, at("c/alias.txt"));
    }
    if (links) {
        PROVEN_TEST_ASSERT(proven_fs_symlink(g_heap, at("c/src.txt"), at("c/srclink")) == PROVEN_OK, "symlink to src", NULL);
        PROVEN_TEST_ASSERT(proven_fs_copy_file(g_heap, at("c/dst.txt"), at("c/srclink"), NULL) == PROVEN_ERR_EXISTS && has("c/src.txt", "SOURCE"),
                           "a link at dst counts as taken; never written through", NULL);
        PROVEN_TEST_ASSERT(proven_fs_copy_file(g_heap, at("c/srclink"), at("c/fromlink.txt"), NULL) == PROVEN_OK && has("c/fromlink.txt", "SOURCE"),
                           "a link at src is followed", NULL);
    }

    {
        /* 3 MiB, cancelled after the first MiB: no file, no staging file. */
        proven_size_t big = 3u * 1024u * 1024u;
        proven_result_mem_mut_t m = g_heap.alloc_fn(g_heap.ctx, big, 16);
        PROVEN_TEST_ASSERT(m.err == PROVEN_OK, "alloc 3 MiB", NULL);
        memset(m.value.ptr, 'z', big);
        PROVEN_TEST_ASSERT(proven_fs_write_file(g_heap, at("c/big.bin"), (proven_mem_view_t){ .ptr = m.value.ptr, .size = big }) == PROVEN_OK,
                           "write big", NULL);
        g_heap.free_fn(g_heap.ctx, m.value.ptr);
        int calls = 0;
        o = (proven_fs_op_opts_t){ .progress = cancel_after_first, .progress_ctx = &calls, .out_rec = &rec, .rec_alloc = g_heap };
        PROVEN_TEST_ASSERT(proven_fs_copy_file(g_heap, at("c/big.bin"), at("c/big2.bin"), &o) == PROVEN_ERR_CANCELLED, "cancelled", NULL);
        PROVEN_TEST_ASSERT(calls >= 1 && !exists("c/big2.bin") && !has_staging("c"), "nothing left behind", NULL);
        PROVEN_TEST_ASSERT(rec.err == PROVEN_ERR_CANCELLED, "the receipt records the failure", NULL);
        proven_fs_op_record_release(g_heap, &rec);
        PROVEN_TEST_ASSERT(proven_fs_copy_file(g_heap, at("c/big.bin"), at("c/big2.bin"), NULL) == PROVEN_OK, "uncancelled copy of 3 MiB", NULL);
        proven_fs_stat_t st;
        PROVEN_TEST_ASSERT(proven_fs_stat(g_heap, at("c/big2.bin"), &st) == PROVEN_OK && st.size == big, "full size", NULL);
        last_t last = {0};
        o = (proven_fs_op_opts_t){ .progress = remember_last, .progress_ctx = &last };
        PROVEN_TEST_ASSERT(proven_fs_copy_file(g_heap, at("c/big.bin"), at("c/big3.bin"), &o) == PROVEN_OK &&
                           last.calls >= 1 && last.done == big && last.total == big, "the last progress call: done equals total", NULL);
    }
#if T_WIN
    {
        /* CopyFileExW (D-103): another stream of the file - a download's Mark of the Web - comes along. */
        char text[64] = "ZONE3";
        PROVEN_TEST_ASSERT(put("c/ads.txt", "MAIN") && stream_io("c/ads.txt", "pv.mark", text, sizeof text, true),
                           "a file with a second stream", NULL);
        PROVEN_TEST_ASSERT(proven_fs_copy_file(g_heap, at("c/ads.txt"), at("c/ads2.txt"), NULL) == PROVEN_OK && has("c/ads2.txt", "MAIN"),
                           "copied", NULL);
        text[0] = 0;
        PROVEN_TEST_ASSERT(stream_io("c/ads2.txt", "pv.mark", text, sizeof text, false) && strcmp(text, "ZONE3") == 0,
                           "the second stream came with it", NULL);
        /* A read-only source: the copy is read-only too, and nothing is left under a staging name. */
        PROVEN_TEST_ASSERT(put("c/rosrc.txt", "FIXED") && proven_fs_chmod(g_heap, at("c/rosrc.txt"), (proven_fs_perms_t)0444) == PROVEN_OK,
                           "a read-only source", NULL);
        o = (proven_fs_op_opts_t){ .flags = PROVEN_FS_OP_SYNC };
        PROVEN_TEST_ASSERT(proven_fs_copy_file(g_heap, at("c/rosrc.txt"), at("c/rodst.txt"), &o) == PROVEN_OK && has("c/rodst.txt", "FIXED"),
                           "copied, synced", NULL);
        proven_fs_stat_t a, b;
        PROVEN_TEST_ASSERT(proven_fs_stat(g_heap, at("c/rosrc.txt"), &a) == PROVEN_OK && proven_fs_stat(g_heap, at("c/rodst.txt"), &b) == PROVEN_OK &&
                           (b.attrs & PROVEN_FS_ATTR_READONLY) && a.modified_at == b.modified_at && !has_staging("c"),
                           "read-only and its time kept; no staging file", NULL);
        PROVEN_TEST_ASSERT(proven_fs_chmod(g_heap, at("c/rosrc.txt"), (proven_fs_perms_t)0644) == PROVEN_OK &&
                           proven_fs_chmod(g_heap, at("c/rodst.txt"), (proven_fs_perms_t)0644) == PROVEN_OK, "writable again", NULL);
    }
#endif
    PROVEN_TEST_ASSERT(proven_fs_copy_file(g_heap, at("c"), at("c/x"), NULL) == PROVEN_ERR_INVALID_STATE, "a directory is not a file", NULL);
    o = (proven_fs_op_opts_t){ .out_rec = &rec };   /* no rec_alloc */
    PROVEN_TEST_ASSERT(proven_fs_copy_file(g_heap, at("c/src.txt"), at("c/y"), &o) == PROVEN_ERR_INVALID_ARG && !exists("c/y"),
                       "a receipt without an allocator is refused up front", NULL);

    /* ------------------------------------------------------------------ */
    PROVEN_TEST_SECTION("remove_tree", "Verify children-first removal that removes links as links, refuses read-only without FORCE, and reports a missing path.", NULL);
    PROVEN_TEST_ASSERT(proven_fs_mkdir(g_heap, at("outside")) == PROVEN_OK && put("outside/sentinel", "KEEP"), "outside sentinel", NULL);
    PROVEN_TEST_ASSERT(proven_fs_mkdir_all(g_heap, at("r/a/b")) == PROVEN_OK, "mkdir r/a/b", NULL);
    PROVEN_TEST_ASSERT(put("r/a/b/f1", "1") && put("r/a/f2", "2") && put("r/f3", "3"), "files", NULL);
    if (links) {
        PROVEN_TEST_ASSERT(proven_fs_symlink(g_heap, at("outside"), at("r/a/out")) == PROVEN_OK, "dir link to outside", NULL);
        PROVEN_TEST_ASSERT(proven_fs_symlink(g_heap, at("outside/sentinel"), at("r/sl")) == PROVEN_OK, "file link to outside", NULL);
    }
    bool junction = false;
#if T_WIN
    {
        /* A junction: the link any Windows user can make, and the one a tree walk meets. */
        char cmd[2400], jl[1024], jt[1024];
        snprintf(jl, sizeof jl, "%s\\r\\a\\jn", g_root);
        snprintf(jt, sizeof jt, "%s\\outside", g_root);
        for (char *c = jl; *c; ++c) if (*c == '/') *c = '\\';
        for (char *c = jt; *c; ++c) if (*c == '/') *c = '\\';
        snprintf(cmd, sizeof cmd, "cmd /c mklink /J \"%s\" \"%s\" >nul 2>nul", jl, jt);
        junction = system(cmd) == 0 && exists("r/a/jn");
        if (!junction) PROVEN_TEST_INFO("mklink /J refused here: the junction check did not run");
    }
#endif
    PROVEN_TEST_ASSERT(put("r/a/ro", "RO") && proven_fs_chmod(g_heap, at("r/a/ro"), (proven_fs_perms_t)0444) == PROVEN_OK, "read-only file", NULL);
    PROVEN_TEST_ASSERT(proven_fs_remove_tree(g_heap, at("r"), NULL) == PROVEN_ERR_PERMISSION && exists("r/a/ro"),
                       "read-only stops it without FORCE", NULL);
    o = (proven_fs_op_opts_t){ .flags = PROVEN_FS_OP_FORCE_READONLY, .out_rec = &rec, .rec_alloc = g_heap };
    PROVEN_TEST_ASSERT(proven_fs_remove_tree(g_heap, at("r"), &o) == PROVEN_OK && !exists("r"), "FORCE removes all", NULL);
    PROVEN_TEST_ASSERT(rec.op == PROVEN_FS_OP_REMOVE_TREE && !rec.reversible && rec.items_affected >= 1, "receipt: not reversible", NULL);
    proven_fs_op_record_release(g_heap, &rec);
    PROVEN_TEST_ASSERT(has("outside/sentinel", "KEEP"), "the link's target survives", NULL);
    if (junction) PROVEN_TEST_ASSERT(has("outside/sentinel", "KEEP"), "a junction is removed as a link: its target survives", NULL);
    PROVEN_TEST_ASSERT(proven_fs_remove_tree(g_heap, at("r"), NULL) == PROVEN_ERR_NOT_FOUND, "missing: NOT_FOUND", NULL);
    if (links) {
        PROVEN_TEST_ASSERT(proven_fs_symlink(g_heap, at("outside"), at("toplink")) == PROVEN_OK, "a link at the top", NULL);
        PROVEN_TEST_ASSERT(proven_fs_remove_tree(g_heap, at("toplink"), NULL) == PROVEN_OK && !exists("toplink") && has("outside/sentinel", "KEEP"),
                           "the top link is removed as a link", NULL);
    }

    /* ------------------------------------------------------------------ */
    PROVEN_TEST_SECTION("copy_tree", "Verify a recursive copy, link policies, refusal into itself, clash at the top, merge, and rollback.", NULL);
    PROVEN_TEST_ASSERT(proven_fs_mkdir_all(g_heap, at("t/sub/deep")) == PROVEN_OK && proven_fs_mkdir(g_heap, at("t/empty")) == PROVEN_OK, "tree", NULL);
    PROVEN_TEST_ASSERT(put("t/f", "F") && put("t/sub/g", "G") && put("t/sub/deep/h", "H"), "tree files", NULL);
    o = (proven_fs_op_opts_t){ .out_rec = &rec, .rec_alloc = g_heap };
    PROVEN_TEST_ASSERT(proven_fs_copy_tree(g_heap, at("t"), at("t2"), &o) == PROVEN_OK, "copy t to t2", NULL);
    PROVEN_TEST_ASSERT(has("t2/f", "F") && has("t2/sub/g", "G") && has("t2/sub/deep/h", "H") && exists("t2/empty"), "everything there", NULL);
    PROVEN_TEST_ASSERT(rec.reversible && rec.inverse_op == PROVEN_FS_OP_REMOVE_TREE && rec.items_affected == 7 && rec.bytes_transferred == 3,
                       "receipt: 7 entries, 3 bytes", NULL);
    proven_fs_op_record_release(g_heap, &rec);
    PROVEN_TEST_ASSERT(proven_fs_copy_tree(g_heap, at("t"), at("t2"), NULL) == PROVEN_ERR_EXISTS, "CLASH_FAIL at the top", NULL);
    PROVEN_TEST_ASSERT(proven_fs_copy_tree(g_heap, at("t"), at("t/sub/inside"), NULL) == PROVEN_ERR_INVALID_ARG && !exists("t/sub/inside"),
                       "into itself: refused, nothing made", NULL);
    PROVEN_TEST_ASSERT(proven_fs_copy_tree(g_heap, at("t"), at("t"), NULL) == PROVEN_ERR_INVALID_ARG, "onto itself: refused", NULL);
    o = (proven_fs_op_opts_t){ .clash = PROVEN_FS_CLASH_RENAME_FREE };
    PROVEN_TEST_ASSERT(proven_fs_copy_tree(g_heap, at("t"), at("t2"), &o) == PROVEN_OK && has("t2 (2)/sub/deep/h", "H"), "RENAME_FREE: t2 (2)", NULL);
    PROVEN_TEST_ASSERT(put("t2/f", "CHANGED") && proven_fs_remove(g_heap, at("t2/sub/g")) == PROVEN_OK, "change the copy", NULL);
    o = (proven_fs_op_opts_t){ .clash = PROVEN_FS_CLASH_SKIP, .out_rec = &rec, .rec_alloc = g_heap };
    PROVEN_TEST_ASSERT(proven_fs_copy_tree(g_heap, at("t"), at("t2"), &o) == PROVEN_OK && has("t2/f", "CHANGED") && has("t2/sub/g", "G"),
                       "merge with SKIP: existing kept, missing filled", NULL);
    PROVEN_TEST_ASSERT(!rec.reversible && rec.items_skipped >= 2, "a merge is not reversible", NULL);
    proven_fs_op_record_release(g_heap, &rec);
    o.clash = PROVEN_FS_CLASH_OVERWRITE;
    PROVEN_TEST_ASSERT(proven_fs_copy_tree(g_heap, at("t"), at("t2"), &o) == PROVEN_OK && has("t2/f", "F"), "merge with OVERWRITE", NULL);
    proven_fs_op_record_release(g_heap, &rec);
    if (links) {
        PROVEN_TEST_ASSERT(proven_fs_symlink(g_heap, sv("sub/g"), at("t/lnk")) == PROVEN_OK, "a link in the tree", NULL);
        PROVEN_TEST_ASSERT(proven_fs_copy_tree(g_heap, at("t"), at("t3"), NULL) == PROVEN_ERR_IS_LINK && !exists("t3"),
                           "LINKS_REFUSE: IS_LINK and rolled back", NULL);
        o = (proven_fs_op_opts_t){ .links = PROVEN_FS_LINKS_SKIP };
        PROVEN_TEST_ASSERT(proven_fs_copy_tree(g_heap, at("t"), at("t3"), &o) == PROVEN_OK && !exists("t3/lnk") && has("t3/f", "F"),
                           "LINKS_SKIP", NULL);
        o.links = PROVEN_FS_LINKS_COPY;
        PROVEN_TEST_ASSERT(proven_fs_copy_tree(g_heap, at("t"), at("t4"), &o) == PROVEN_OK, "LINKS_COPY", NULL);
        proven_result_u8str_t lt = proven_fs_readlink(g_heap, at("t4/lnk"));
        PROVEN_TEST_ASSERT(lt.err == PROVEN_OK && proven_u8str_view_eq(proven_u8str_as_view(&lt.value), sv(T_WIN ? "sub\\g" : "sub/g")),
                           "the link text copied (Windows stores / as \\)", NULL);
        if (lt.err == PROVEN_OK) proven_u8str_destroy(g_heap, &lt.value);
        (void)proven_fs_remove(g_heap, at("t/lnk"));
    }
    if (!T_WIN) {
        /* An unreadable file part way: the copy fails and the half-made tree is taken away. */
        PROVEN_TEST_ASSERT(proven_fs_chmod(g_heap, at("t/sub/g"), (proven_fs_perms_t)0) == PROVEN_OK, "make g unreadable", NULL);
        proven_result_file_t probe = proven_fs_open(g_heap, at("t/sub/g"), PROVEN_FS_READ);
        if (probe.err == PROVEN_OK) {
            (void)proven_fs_close(probe.value);
            PROVEN_TEST_INFO("running with privileges that read a mode-0 file: rollback check skipped");
        } else {
            PROVEN_TEST_ASSERT(proven_fs_copy_tree(g_heap, at("t"), at("t5"), NULL) == PROVEN_ERR_PERMISSION && !exists("t5"),
                               "failure rolls back what this call made", NULL);
            o = (proven_fs_op_opts_t){ .flags = PROVEN_FS_OP_KEEP_PARTIAL };
            PROVEN_TEST_ASSERT(proven_fs_copy_tree(g_heap, at("t"), at("t5"), &o) == PROVEN_ERR_PERMISSION && exists("t5"),
                               "... unless KEEP_PARTIAL", NULL);
        }
        PROVEN_TEST_ASSERT(proven_fs_chmod(g_heap, at("t/sub/g"), (proven_fs_perms_t)0644) == PROVEN_OK, "restore g", NULL);
    }

    /* ------------------------------------------------------------------ */
    PROVEN_TEST_SECTION("move", "Verify a rename with clash policies, a directory move, refusal of a hard-link alias, and the receipt.", NULL);
    PROVEN_TEST_ASSERT(proven_fs_mkdir(g_heap, at("m")) == PROVEN_OK && put("m/one", "ONE") && put("m/two", "TWO"), "move fixtures", NULL);
    o = (proven_fs_op_opts_t){ .out_rec = &rec, .rec_alloc = g_heap };
    PROVEN_TEST_ASSERT(proven_fs_move(g_heap, at("m/one"), at("m/uno"), &o) == PROVEN_OK && !exists("m/one") && has("m/uno", "ONE"), "rename", NULL);
    PROVEN_TEST_ASSERT(rec.reversible && rec.inverse_op == PROVEN_FS_OP_MOVE && !rec.cross_volume, "receipt: reversible move", NULL);
    proven_fs_op_record_release(g_heap, &rec);
    PROVEN_TEST_ASSERT(proven_fs_move(g_heap, at("m/uno"), at("m/two"), NULL) == PROVEN_ERR_EXISTS && has("m/two", "TWO") && has("m/uno", "ONE"),
                       "CLASH_FAIL: both intact", NULL);
    o = (proven_fs_op_opts_t){ .clash = PROVEN_FS_CLASH_RENAME_FREE };
    PROVEN_TEST_ASSERT(proven_fs_move(g_heap, at("m/uno"), at("m/two"), &o) == PROVEN_OK && has("m/two (2)", "ONE"), "RENAME_FREE", NULL);
    o.clash = PROVEN_FS_CLASH_OVERWRITE;
    PROVEN_TEST_ASSERT(proven_fs_move(g_heap, at("m/two (2)"), at("m/two"), &o) == PROVEN_OK && has("m/two", "ONE") && !exists("m/two (2)"),
                       "OVERWRITE", NULL);
    if (proven_fs_link(g_heap, at("m/two"), at("m/hl")) == PROVEN_OK) {
        PROVEN_TEST_ASSERT(proven_fs_move(g_heap, at("m/two"), at("m/hl"), &o) == PROVEN_ERR_INVALID_ARG && exists("m/two") && exists("m/hl"),
                           "onto its own hard link: refused (rename would do nothing)", NULL);
    }
    PROVEN_TEST_ASSERT(proven_fs_move(g_heap, at("t2 (2)"), at("m/tree"), NULL) == PROVEN_OK && has("m/tree/sub/deep/h", "H"), "a directory moves", NULL);
    PROVEN_TEST_ASSERT(proven_fs_move(g_heap, at("m/nothing"), at("m/x"), NULL) == PROVEN_ERR_NOT_FOUND, "missing source", NULL);
#if !T_WIN
    {
        /* Across file systems: refused unless allowed, then copied and the source removed. */
        proven_fs_stat_t a, b;
        if (proven_fs_stat(g_heap, sv("/dev/shm"), &a) == PROVEN_OK && proven_fs_stat(g_heap, sv(g_root), &b) == PROVEN_OK && a.dev != b.dev) {
            char far_file[256], far_dir[256];
            snprintf(far_file, sizeof far_file, "/dev/shm/proven_ops_test_%llu", (unsigned long long)b.ino);
            snprintf(far_dir, sizeof far_dir, "/dev/shm/proven_ops_test_dir_%llu", (unsigned long long)b.ino);
            PROVEN_TEST_ASSERT(proven_fs_move(g_heap, at("m/two"), sv(far_file), NULL) == PROVEN_ERR_UNSUPPORTED && has("m/two", "ONE"),
                               "cross-volume without the flag: UNSUPPORTED, source intact", NULL);
            o = (proven_fs_op_opts_t){ .flags = PROVEN_FS_OP_ALLOW_CROSS_VOLUME, .out_rec = &rec, .rec_alloc = g_heap };
            PROVEN_TEST_ASSERT(proven_fs_move(g_heap, at("m/two"), sv(far_file), &o) == PROVEN_OK && !exists("m/two"), "cross-volume file move", NULL);
            PROVEN_TEST_ASSERT(rec.cross_volume && rec.reversible, "receipt: cross_volume", NULL);
            proven_fs_op_record_release(g_heap, &rec);
            o = (proven_fs_op_opts_t){ .flags = PROVEN_FS_OP_ALLOW_CROSS_VOLUME };
            PROVEN_TEST_ASSERT(proven_fs_move(g_heap, sv(far_file), at("m/back"), &o) == PROVEN_OK && has("m/back", "ONE"), "and back", NULL);
            PROVEN_TEST_ASSERT(proven_fs_move(g_heap, at("m/tree"), sv(far_dir), &o) == PROVEN_OK && !exists("m/tree"), "cross-volume tree move", NULL);
            PROVEN_TEST_ASSERT(proven_fs_move(g_heap, sv(far_dir), at("m/tree"), &o) == PROVEN_OK && has("m/tree/sub/deep/h", "H"), "and back", NULL);

            /* A tree holding what a copy cannot carry is not moved: nothing of it may be lost. */
            PROVEN_TEST_ASSERT(put("m/tree/ro", "RO") && proven_fs_chmod(g_heap, at("m/tree/ro"), (proven_fs_perms_t)0444) == PROVEN_OK &&
                               put("m/tree/x.pvtmp0123456789abc", "S"), "a read-only file and a staging-named one", NULL);
            if (links) PROVEN_TEST_ASSERT(proven_fs_symlink(g_heap, sv("sub/deep/h"), at("m/tree/lnk")) == PROVEN_OK, "a link", NULL);
            char fifo[1024];
            snprintf(fifo, sizeof fifo, "%s/m/tree/pipe", g_root);
            if (mkfifo(fifo, 0600) == 0) {
                PROVEN_TEST_ASSERT(proven_fs_move(g_heap, at("m/tree"), sv(far_dir), &o) == PROVEN_ERR_INVALID_STATE &&
                                   exists("m/tree/pipe") && has("m/tree/ro", "RO"), "a FIFO inside: refused, the source whole", NULL);
                PROVEN_TEST_ASSERT(proven_fs_stat(g_heap, sv(far_dir), &a) != PROVEN_OK, "and the half copy taken away", NULL);
                PROVEN_TEST_ASSERT(proven_fs_remove(g_heap, at("m/tree/pipe")) == PROVEN_OK, "remove the FIFO", NULL);
            } else {
                PROVEN_TEST_INFO("mkfifo refused here: the FIFO check did not run");
            }
            PROVEN_TEST_ASSERT(proven_fs_move(g_heap, at("m/tree"), sv(far_dir), &o) == PROVEN_OK && !exists("m/tree"),
                               "read-only entries, links and staging names all move", NULL);
            PROVEN_TEST_ASSERT(proven_fs_move(g_heap, sv(far_dir), at("m/tree"), &o) == PROVEN_OK && has("m/tree/ro", "RO") &&
                               has("m/tree/x.pvtmp0123456789abc", "S"), "and back, all of it", NULL);
            PROVEN_TEST_ASSERT(proven_fs_chmod(g_heap, at("m/tree/sub"), (proven_fs_perms_t)0700) == PROVEN_OK &&
                               proven_fs_move(g_heap, at("m/tree"), sv(far_dir), &o) == PROVEN_OK, "a 0700 directory inside", NULL);
            char far_sub[300];
            snprintf(far_sub, sizeof far_sub, "%s/sub", far_dir);
            PROVEN_TEST_ASSERT(proven_fs_stat(g_heap, sv(far_sub), &a) == PROVEN_OK && a.perms == 0700, "keeps its mode across volumes", NULL);
            PROVEN_TEST_ASSERT(proven_fs_move(g_heap, sv(far_dir), at("m/tree"), &o) == PROVEN_OK, "and back", NULL);
            if (links) {
                proven_result_u8str_t lt = proven_fs_readlink(g_heap, at("m/tree/lnk"));
                PROVEN_TEST_ASSERT(lt.err == PROVEN_OK && proven_u8str_view_eq(proven_u8str_as_view(&lt.value), sv("sub/deep/h")),
                                   "the link moved as a link", NULL);
                if (lt.err == PROVEN_OK) proven_u8str_destroy(g_heap, &lt.value);
            }
        } else {
            PROVEN_TEST_INFO("no second file system at /dev/shm: cross-volume move not exercised");
        }
    }
#endif

    /* ------------------------------------------------------------------ */
    PROVEN_TEST_SECTION("replace_keeping", "Verify the swap with a kept backup, a stale read-only backup, no target, and no backup.", NULL);
    PROVEN_TEST_ASSERT(proven_fs_mkdir(g_heap, at("k")) == PROVEN_OK && put("k/doc", "V1") && put("k/doc.new", "V2"), "fixtures", NULL);
    o = (proven_fs_op_opts_t){ .out_rec = &rec, .rec_alloc = g_heap };
    PROVEN_TEST_ASSERT(proven_fs_replace_keeping(g_heap, at("k/doc"), at("k/doc.new"), at("k/doc.bak"), &o) == PROVEN_OK, "replace keeping", NULL);
    PROVEN_TEST_ASSERT(has("k/doc", "V2") && has("k/doc.bak", "V1") && !exists("k/doc.new"), "target new, backup old, replacement gone", NULL);
    PROVEN_TEST_ASSERT(rec.reversible && rec.inverse_op == PROVEN_FS_OP_REPLACE_KEEPING && rec.backup_or_trash_path.size > 0, "receipt", NULL);
    proven_fs_op_record_release(g_heap, &rec);
    PROVEN_TEST_ASSERT(put("k/doc.new", "V3") && proven_fs_chmod(g_heap, at("k/doc.bak"), (proven_fs_perms_t)0444) == PROVEN_OK, "stale ro backup", NULL);
    PROVEN_TEST_ASSERT(proven_fs_replace_keeping(g_heap, at("k/doc"), at("k/doc.new"), at("k/doc.bak"), NULL) == PROVEN_ERR_PERMISSION &&
                       has("k/doc", "V2") && has("k/doc.bak", "V1") && has("k/doc.new", "V3"), "a read-only backup is not replaced", NULL);
    o = (proven_fs_op_opts_t){ .flags = PROVEN_FS_OP_OVERWRITE_READONLY };
    PROVEN_TEST_ASSERT(proven_fs_replace_keeping(g_heap, at("k/doc"), at("k/doc.new"), at("k/doc.bak"), &o) == PROVEN_OK &&
                       has("k/doc", "V3") && has("k/doc.bak", "V2"), "... unless allowed", NULL);
    PROVEN_TEST_ASSERT(put("k/fresh.new", "N"), "fresh", NULL);
    PROVEN_TEST_ASSERT(proven_fs_replace_keeping(g_heap, at("k/fresh"), at("k/fresh.new"), at("k/fresh.bak"), NULL) == PROVEN_OK &&
                       has("k/fresh", "N") && !exists("k/fresh.bak"), "no target: a rename, no backup", NULL);
    PROVEN_TEST_ASSERT(put("k/doc.new", "V4"), "v4", NULL);
    PROVEN_TEST_ASSERT(proven_fs_replace_keeping(g_heap, at("k/doc"), at("k/doc.new"), sv(""), NULL) == PROVEN_OK && has("k/doc", "V4") &&
                       has("k/doc.bak", "V2"), "an empty backup keeps nothing", NULL);
    PROVEN_TEST_ASSERT(proven_fs_replace_keeping(g_heap, at("k/doc"), at("k/none"), at("k/doc.bak"), NULL) == PROVEN_ERR_NOT_FOUND &&
                       has("k/doc", "V4"), "a missing replacement", NULL);
    if (!T_WIN) {
        /* A swap that fails (the target's directory not writable) keeps the older backup. */
        PROVEN_TEST_ASSERT(proven_fs_mkdir(g_heap, at("kt")) == PROVEN_OK && proven_fs_mkdir(g_heap, at("kb")) == PROVEN_OK &&
                           put("kt/doc", "V1") && put("kb/doc.new", "V2") && put("kb/doc.bak", "OLD"), "fixtures", NULL);
        PROVEN_TEST_ASSERT(proven_fs_chmod(g_heap, at("kt"), (proven_fs_perms_t)0555) == PROVEN_OK, "kt read-only", NULL);
        if (put("kt/probe", "P")) {
            PROVEN_TEST_INFO("running with privileges that write a 0555 directory: failed-swap check skipped");
        } else {
            PROVEN_TEST_ASSERT(proven_fs_replace_keeping(g_heap, at("kt/doc"), at("kb/doc.new"), at("kb/doc.bak"), NULL) == PROVEN_ERR_PERMISSION,
                               "the swap fails", NULL);
            PROVEN_TEST_ASSERT(has("kt/doc", "V1") && has("kb/doc.new", "V2") && has("kb/doc.bak", "OLD") && !has_staging("kb"),
                               "target, replacement and the older backup as they were", NULL);
        }
        PROVEN_TEST_ASSERT(proven_fs_chmod(g_heap, at("kt"), (proven_fs_perms_t)0755) == PROVEN_OK, "kt writable", NULL);
        PROVEN_TEST_ASSERT(proven_fs_replace_keeping(g_heap, at("kt/doc"), at("kb/doc.new"), at("kb/doc.bak"), NULL) == PROVEN_OK &&
                           has("kt/doc", "V2") && has("kb/doc.bak", "V1") && !has_staging("kb"), "then it goes through", NULL);
    }

    /* ------------------------------------------------------------------ */
    PROVEN_TEST_SECTION("scoped forms", "Verify the scoped forms stay inside their scopes, check capabilities and rules, and say why they refused.", NULL);
    {
        PROVEN_TEST_ASSERT(proven_fs_mkdir_all(g_heap, at("sc/a/sub")) == PROVEN_OK && proven_fs_mkdir(g_heap, at("sc2")) == PROVEN_OK &&
                           put("sc/a/f.txt", "SF") && put("sc/a/sub/g", "SG") && put("secret", "OUT"), "scope fixtures", NULL);
        proven_result_scope_t sc = proven_fs_scope_open(g_heap, at("sc"), proven_fs_policy_strict(PROVEN_FS_ALLOW_ALL));
        proven_result_scope_t sc2 = proven_fs_scope_open(g_heap, at("sc2"), proven_fs_policy_strict(PROVEN_FS_ALLOW_ALL));
        proven_result_scope_t ro = proven_fs_scope_open(g_heap, at("sc2"), proven_fs_policy_strict(PROVEN_FS_ALLOW_READ | PROVEN_FS_ALLOW_TRAVERSE));
        PROVEN_TEST_ASSERT(sc.err == PROVEN_OK && sc2.err == PROVEN_OK && ro.err == PROVEN_OK, "scopes open", NULL);
        proven_fs_deny_reason_t deny;

        o = (proven_fs_op_opts_t){ .clash = PROVEN_FS_CLASH_RENAME_FREE, .out_rec = &rec, .rec_alloc = g_heap };
        PROVEN_TEST_ASSERT(proven_fs_scope_copy_file(g_heap, &sc.value, sv("a/f.txt"), &sc.value, sv("a/f.txt"), &o, &deny) == PROVEN_OK &&
                           has("sc/a/f (2).txt", "SF") && deny.kind == PROVEN_FS_DENY_NONE, "copy beside itself in a scope", NULL);
        PROVEN_TEST_ASSERT(proven_u8str_view_eq(rec.dst_path, sv("a/f (2).txt")) && proven_u8str_view_eq(rec.src_path, sv("a/f.txt")),
                           "the receipt holds the scope-relative paths", NULL);
        proven_fs_op_record_release(g_heap, &rec);
        PROVEN_TEST_ASSERT(proven_fs_scope_copy_file(g_heap, &sc.value, sv("../secret"), &sc.value, sv("x"), NULL, &deny) == PROVEN_ERR_PERMISSION &&
                           deny.kind == PROVEN_FS_DENY_ESCAPE_OR_DOTDOT && !exists("sc/x"), "a source outside: refused, and why", NULL);
        PROVEN_TEST_ASSERT(proven_fs_scope_copy_file(g_heap, &sc.value, sv("a/f.txt"), &sc.value, sv("../x"), NULL, &deny) == PROVEN_ERR_PERMISSION &&
                           deny.kind == PROVEN_FS_DENY_ESCAPE_OR_DOTDOT && !exists("x"), "a destination outside: refused", NULL);
        PROVEN_TEST_ASSERT(proven_fs_scope_copy_file(g_heap, &sc.value, sv("a/f.txt"), &ro.value, sv("f"), NULL, &deny) == PROVEN_ERR_PERMISSION &&
                           deny.kind == PROVEN_FS_DENY_CAPABILITY && !exists("sc2/f"), "no CREATE: refused as a capability", NULL);
        if (links) {
            PROVEN_TEST_ASSERT(proven_fs_symlink(g_heap, sv(g_root), at("sc/out")) == PROVEN_OK &&
                               proven_fs_symlink(g_heap, sv("../f.txt"), at("sc/a/sub/l")) == PROVEN_OK, "links in the scope", NULL);
            PROVEN_TEST_ASSERT(proven_fs_scope_copy_file(g_heap, &sc.value, sv("out/secret"), &sc.value, sv("y"), NULL, &deny) != PROVEN_OK &&
                               deny.kind == PROVEN_FS_DENY_SYMLINK_OR_REPARSE && !exists("sc/y"), "through a link: refused", NULL);
            o = (proven_fs_op_opts_t){ .links = PROVEN_FS_LINKS_COPY };
            PROVEN_TEST_ASSERT(proven_fs_scope_copy_tree(g_heap, &sc.value, sv("a"), &sc2.value, sv("a"), &o, &deny) == PROVEN_ERR_INVALID_ARG &&
                               !exists("sc2/a"), "a scope makes no link", NULL);
        }
        o = (proven_fs_op_opts_t){ .links = PROVEN_FS_LINKS_SKIP };
        PROVEN_TEST_ASSERT(proven_fs_scope_copy_tree(g_heap, &sc.value, sv("a"), &sc2.value, sv("a"), &o, &deny) == PROVEN_OK &&
                           has("sc2/a/sub/g", "SG") && !exists("sc2/a/sub/l"), "a tree between scopes", NULL);
        /* The second name lives in a directory of its own: a refused removal keeps what it already
         * removed (as the path form does), and the readdir order would decide what that is in "a". */
        if (proven_fs_mkdir(g_heap, at("sc/h")) == PROVEN_OK && proven_fs_link(g_heap, at("sc/a/sub/g"), at("sc/h/hl")) == PROVEN_OK) {
            PROVEN_TEST_ASSERT(proven_fs_scope_copy_tree(g_heap, &sc.value, sv("a"), &sc2.value, sv("b"), &o, &deny) == PROVEN_ERR_PERMISSION &&
                               !exists("sc2/b"), "a hard-linked file inside: NO_HARDLINKED_FILES, rolled back", NULL);
            PROVEN_TEST_ASSERT(proven_fs_scope_remove_tree(g_heap, &sc.value, sv("h"), NULL, &deny) == PROVEN_ERR_PERMISSION &&
                               exists("sc/h/hl"), "... and remove_tree stops on it too", NULL);
            (void)proven_fs_remove(g_heap, at("sc/h/hl"));
        }
        (void)proven_fs_remove(g_heap, at("sc/h"));
        PROVEN_TEST_ASSERT(proven_fs_scope_copy_tree(g_heap, &sc.value, sv(""), &sc2.value, sv("all"), &o, &deny) == PROVEN_ERR_INVALID_ARG,
                           "the root itself is not copied", NULL);

        PROVEN_TEST_ASSERT(proven_fs_scope_move(g_heap, &sc.value, sv("a/f (2).txt"), &sc2.value, sv("moved.txt"), NULL, &deny) == PROVEN_OK &&
                           has("sc2/moved.txt", "SF") && !exists("sc/a/f (2).txt"), "a move between scopes", NULL);
        PROVEN_TEST_ASSERT(proven_fs_scope_move(g_heap, &sc2.value, sv("moved.txt"), &sc.value, sv("../escape"), NULL, &deny) == PROVEN_ERR_PERMISSION &&
                           has("sc2/moved.txt", "SF") && !exists("escape"), "a move out: refused", NULL);
        PROVEN_TEST_ASSERT(proven_fs_scope_move(g_heap, &ro.value, sv("moved.txt"), &ro.value, sv("m2"), NULL, &deny) == PROVEN_ERR_PERMISSION &&
                           deny.kind == PROVEN_FS_DENY_CAPABILITY, "no RENAME: refused", NULL);

        PROVEN_TEST_ASSERT(proven_fs_scope_replace_keeping(g_heap, &sc2.value, sv("moved.txt"), sv("a/sub/g"), sv("moved.bak"), NULL, &deny) == PROVEN_OK &&
                           has("sc2/moved.txt", "SG") && has("sc2/moved.bak", "SF") && !exists("sc2/a/sub/g"), "replace keeping, scoped", NULL);
        proven_result_u8str_t fn = proven_fs_scope_free_name(g_heap, &sc2.value, sv(""), sv("moved.txt"), &deny);
        PROVEN_TEST_ASSERT(fn.err == PROVEN_OK && proven_u8str_view_eq(proven_u8str_as_view(&fn.value), sv("moved (2).txt")), "free name, scoped", NULL);
        if (fn.err == PROVEN_OK) proven_u8str_destroy(g_heap, &fn.value);

        PROVEN_TEST_ASSERT(proven_fs_scope_remove_tree(g_heap, &ro.value, sv("moved.txt"), NULL, &deny) == PROVEN_ERR_PERMISSION &&
                           deny.kind == PROVEN_FS_DENY_CAPABILITY && exists("sc2/moved.txt"), "no DELETE: refused", NULL);
        PROVEN_TEST_ASSERT(proven_fs_scope_remove_tree(g_heap, &sc2.value, sv("a"), NULL, &deny) == PROVEN_OK && !exists("sc2/a"),
                           "remove a tree, scoped", NULL);
        PROVEN_TEST_ASSERT(proven_fs_scope_remove_tree(g_heap, &sc.value, sv(""), NULL, &deny) == PROVEN_ERR_INVALID_ARG && exists("sc/a"),
                           "the root itself is not removed", NULL);
        PROVEN_TEST_ASSERT(has("secret", "OUT"), "nothing outside touched", NULL);
        proven_fs_scope_close(&sc.value);
        proven_fs_scope_close(&sc2.value);
        proven_fs_scope_close(&ro.value);
    }

    /* ------------------------------------------------------------------ */
    o = (proven_fs_op_opts_t){ .flags = PROVEN_FS_OP_FORCE_READONLY };
    PROVEN_TEST_ASSERT(proven_fs_remove_tree(g_heap, sv(g_root), &o) == PROVEN_OK, "clean up", NULL);
    proven_u8str_destroy(g_heap, &tdir.value);
    PROVEN_TEST_PASS("fs_ops ok");
    return 0;
}
