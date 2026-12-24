/* SPDX-License-Identifier: MIT */
/*
 * RFC-0078 section 10 fault injection for proven_fs (D-106): every file operation and listing that
 * takes an allocator is run with the allocator refusing from the n-th request on, for n = 0, 1, ...
 * until it succeeds. Each refused run must answer PROVEN_ERR_NOMEM, leave nothing allocated, and
 * leave the files as they were (or, for a tree removal, the tree's top still there); the run that
 * succeeds must leave the files as the operation promises.
 */
#include "proven.h"
#include "proven/alloc_check.h"
#include "proven_test.h"
#include <stdio.h>
#include <string.h>
#if !defined(_WIN32) && !defined(_WIN64)
#include <stdlib.h>
#endif

static proven_allocator_t g_heap;
static char g_root[512];

#if defined(_WIN32) || defined(_WIN64)
#define SEP "\\"
#else
#define SEP "/"
#endif

static proven_u8str_view_t sv(const char *s) {
    return (proven_u8str_view_t){ .ptr = (const proven_byte_t *)s, .size = strlen(s) };
}

/* A path under the test's directory; each slot lives until eight more are made. */
static proven_u8str_view_t at(const char *rel) {
    static char bufs[8][1024];
    static int next;
    char *b = bufs[next++ & 7];
    snprintf(b, 1024, "%s" SEP "%s", g_root, rel);
    return sv(b);
}

static bool there(const char *rel) {
    proven_fs_stat_t st;
    return proven_fs_stat(g_heap, at(rel), &st) == PROVEN_OK;
}

static bool holds(const char *rel, const char *text) {
    proven_result_u8str_t r = proven_fs_read_all_u8str(g_heap, at(rel));
    if (r.err != PROVEN_OK) return false;
    bool same = proven_u8str_view_eq(proven_u8str_as_view(&r.value), sv(text));
    proven_u8str_destroy(g_heap, &r.value);
    return same;
}

static void put(const char *rel, const char *text) {
    PROVEN_TEST_ASSERT(proven_fs_write_file(g_heap, at(rel), proven_mem_view_from_u8(sv(text))) == PROVEN_OK, "write", rel);
}

/* How many names `rel` holds: a refused copy must leave no staging file behind. */
static proven_size_t names_in(const char *rel) {
    proven_fs_listing_t l = {0};
    PROVEN_TEST_ASSERT(proven_fs_listing_read(g_heap, at(rel), 0u, &l) == PROVEN_OK, "list", rel);
    proven_size_t n = l.count;
    proven_fs_listing_destroy(g_heap, &l);
    return n;
}

/* The names under `rel`, one level, for a failing check's message. */
static const char *names_text(const char *rel) {
    static char out[1024];
    out[0] = 0;
    proven_fs_listing_t l = {0};
    if (proven_fs_listing_read(g_heap, at(rel), 0u, &l) != PROVEN_OK) return "(unreadable)";
    size_t k = 0;
    for (proven_size_t i = 0; i < l.count && k + 4 < sizeof out; ++i) {
        proven_u8str_view_t n = l.items[i].name;
        for (proven_size_t j = 0; j < n.size && k + 4 < sizeof out; ++j) out[k++] = (char)n.ptr[j];
        out[k++] = ' ';
    }
    out[k] = 0;
    proven_fs_listing_destroy(g_heap, &l);
    return out;
}

static long g_n;   /* the request refused first in the current run */

/* --- the refusing allocator ---------------------------------------------------------------------- */

typedef struct {
    proven_allocator_t inner;
    long fail_after;   /* requests still granted; -1: all */
} fail_ctx_t;

static proven_result_mem_mut_t fail_alloc(void *raw, proven_size_t size, proven_size_t align) {
    fail_ctx_t *c = raw;
    if (c->fail_after == 0) return (proven_result_mem_mut_t){ .err = PROVEN_ERR_NOMEM };
    if (c->fail_after > 0) --c->fail_after;
    return c->inner.alloc_fn(c->inner.ctx, size, align);
}

static proven_result_mem_mut_t fail_realloc(void *raw, void *old, proven_size_t os, proven_size_t ns, proven_size_t align) {
    fail_ctx_t *c = raw;
    if (ns > 0 && c->fail_after == 0) return (proven_result_mem_mut_t){ .err = PROVEN_ERR_NOMEM };
    if (ns > 0 && c->fail_after > 0) --c->fail_after;
    return c->inner.realloc_fn(c->inner.ctx, old, os, ns, align);
}

static void fail_free(void *raw, void *p) {
    fail_ctx_t *c = raw;
    c->inner.free_fn(c->inner.ctx, p);
}

typedef struct {
    const char *name;
    void (*setup)(void);                            /* the files before each run */
    proven_err_t (*run)(proven_allocator_t a);      /* the operation */
    void (*refused)(void);                          /* the files after a refused run */
    void (*done)(void);                             /* the files after the run that succeeds */
} fault_case_t;

/* Run `fc` refusing from the n-th request on, n = 0, 1, ...; returns the requests it needed. */
static long run_faults(const fault_case_t *fc) {
    for (long n = 0; n < 2000; ++n) {
        fc->setup();
        g_n = n;
        fail_ctx_t f = { .inner = g_heap, .fail_after = n };
        proven_allocator_t fa = { .ctx = &f, .alloc_fn = fail_alloc, .realloc_fn = fail_realloc, .free_fn = fail_free };
        proven_alloc_check_t chk;
        proven_alloc_check_entry_t entries[64];
        proven_allocator_t ca = proven_alloc_check_wrap(&chk, fa, entries, 64);
        proven_err_t err = fc->run(ca);
        PROVEN_TEST_ASSERT(proven_alloc_check_live(&chk) == 0 && chk.faults == 0, "nothing left allocated, no misuse", fc->name);
        if (err == PROVEN_OK) {
            fc->done();
            return n;
        }
        if (err != PROVEN_ERR_NOMEM) fprintf(stderr, "%s: refused after %ld requests: error %d\n", fc->name, n, (int)err);
        PROVEN_TEST_ASSERT(err == PROVEN_ERR_NOMEM, "a refused request is PROVEN_ERR_NOMEM", fc->name);
        fc->refused();
    }
    PROVEN_TEST_ASSERT(false, "the operation succeeds once the allocator grants enough", fc->name);
    return -1;
}

static void cleanup(const char *rel) {
    proven_fs_op_opts_t o = { .flags = PROVEN_FS_OP_FORCE_READONLY };
    if (there(rel)) PROVEN_TEST_ASSERT(proven_fs_remove_tree(g_heap, at(rel), &o) == PROVEN_OK, "clean", rel);
}

/* --- copy_file: "cf/src" -> "cf/dst" --- */
static void cf_setup(void) { cleanup("cf"); PROVEN_TEST_ASSERT(proven_fs_mkdir(g_heap, at("cf")) == PROVEN_OK, "mkdir cf", NULL); put("cf" SEP "src", "copy me"); }
static proven_err_t cf_run(proven_allocator_t a) { return proven_fs_copy_file(a, at("cf" SEP "src"), at("cf" SEP "dst"), NULL); }
static void cf_refused(void) { PROVEN_TEST_ASSERT(!there("cf" SEP "dst") && names_in("cf") == 1, "copy_file: no copy, no staging file", NULL); }
static void cf_done(void) { PROVEN_TEST_ASSERT(holds("cf" SEP "dst", "copy me") && names_in("cf") == 2, "copy_file: the copy", NULL); }

/* --- copy_tree: "ct/t" -> "ct/t2" --- */
static void ct_setup(void) {
    cleanup("ct");
    PROVEN_TEST_ASSERT(proven_fs_mkdir(g_heap, at("ct")) == PROVEN_OK && proven_fs_mkdir(g_heap, at("ct" SEP "t")) == PROVEN_OK &&
                       proven_fs_mkdir(g_heap, at("ct" SEP "t" SEP "sub")) == PROVEN_OK, "mkdir ct", NULL);
    put("ct" SEP "t" SEP "a", "A");
    put("ct" SEP "t" SEP "sub" SEP "b", "B");
}
static proven_err_t ct_run(proven_allocator_t a) { return proven_fs_copy_tree(a, at("ct" SEP "t"), at("ct" SEP "t2"), NULL); }
static void ct_refused(void) {
    if (there("ct" SEP "t2") || names_in("ct") != 1) fprintf(stderr, "copy_tree refused from request %ld: ct holds %s\n", g_n, names_text("ct"));
    PROVEN_TEST_ASSERT(!there("ct" SEP "t2") && names_in("ct") == 1, "copy_tree: rolled back whole", NULL);
}
static void ct_done(void) { PROVEN_TEST_ASSERT(holds("ct" SEP "t2" SEP "a", "A") && holds("ct" SEP "t2" SEP "sub" SEP "b", "B"), "copy_tree: the copy", NULL); }

/* --- move: "mv/a" -> "mv/b" --- */
static void mv_setup(void) { cleanup("mv"); PROVEN_TEST_ASSERT(proven_fs_mkdir(g_heap, at("mv")) == PROVEN_OK, "mkdir mv", NULL); put("mv" SEP "a", "move me"); }
static proven_err_t mv_run(proven_allocator_t a) { return proven_fs_move(a, at("mv" SEP "a"), at("mv" SEP "b"), NULL); }
static void mv_refused(void) { PROVEN_TEST_ASSERT(holds("mv" SEP "a", "move me") && !there("mv" SEP "b"), "move: where it was", NULL); }
static void mv_done(void) { PROVEN_TEST_ASSERT(!there("mv" SEP "a") && holds("mv" SEP "b", "move me"), "move: moved", NULL); }

/* --- replace_keeping: "rk/t" replaced by "rk/new", the old kept as "rk/bak" --- */
static void rk_setup(void) {
    cleanup("rk");
    PROVEN_TEST_ASSERT(proven_fs_mkdir(g_heap, at("rk")) == PROVEN_OK, "mkdir rk", NULL);
    put("rk" SEP "t", "old");
    put("rk" SEP "new", "new");
}
static proven_err_t rk_run(proven_allocator_t a) { return proven_fs_replace_keeping(a, at("rk" SEP "t"), at("rk" SEP "new"), at("rk" SEP "bak"), NULL); }
static void rk_refused(void) {
    if (!holds("rk" SEP "t", "old") || !holds("rk" SEP "new", "new") || there("rk" SEP "bak") || names_in("rk") != 2)
        fprintf(stderr, "replace_keeping refused from request %ld: rk holds %s\n", g_n, names_text("rk"));
    PROVEN_TEST_ASSERT(holds("rk" SEP "t", "old") && holds("rk" SEP "new", "new") && !there("rk" SEP "bak") && names_in("rk") == 2,
                       "replace_keeping: nothing swapped", NULL);
}
static void rk_done(void) {
    PROVEN_TEST_ASSERT(holds("rk" SEP "t", "new") && holds("rk" SEP "bak", "old") && !there("rk" SEP "new"), "replace_keeping: swapped, old kept", NULL);
}

/* --- copy_each and move_each: "ea/{f,d/g}" into "eb" ("f" is there already, to be replaced). The
 * refusal of one item does not stop the others, so an item is either whole or as it was. --- */
static proven_err_t each_run_two(proven_allocator_t a, bool move) {
    proven_u8str_view_t v[2] = { at("ea" SEP "f"), at("ea" SEP "d") };
    proven_fs_each_t r[2];
    proven_size_t done = 0;
    const proven_fs_op_opts_t o = { .clash = PROVEN_FS_CLASH_OVERWRITE, .rec_alloc = a };
    proven_err_t err = move ? proven_fs_move_each(a, v, 2, at("eb"), &o, r, &done) : proven_fs_copy_each(a, v, 2, at("eb"), &o, r, &done);
    PROVEN_TEST_ASSERT(done == (proven_size_t)(r[0].err == PROVEN_OK) + (proven_size_t)(r[1].err == PROVEN_OK) && (err == PROVEN_OK) == (done == 2),
                       "_each: the count and the results agree", NULL);
    PROVEN_TEST_ASSERT(holds("eb" SEP "f", r[0].err == PROVEN_OK ? "new" : "old") && there("eb" SEP "d") == (r[1].err == PROVEN_OK), "_each: each item whole or as it was", NULL);
    PROVEN_TEST_ASSERT(there("ea" SEP "f") == !(move && r[0].err == PROVEN_OK) && there("ea" SEP "d" SEP "g") == !(move && r[1].err == PROVEN_OK),
                       "_each: the sources", NULL);
    proven_fs_each_release(a, r, 2);
    return err;
}
static void ea_setup(void) {
    cleanup("ea");
    cleanup("eb");
    PROVEN_TEST_ASSERT(proven_fs_mkdir(g_heap, at("ea")) == PROVEN_OK && proven_fs_mkdir(g_heap, at("ea" SEP "d")) == PROVEN_OK &&
                       proven_fs_mkdir(g_heap, at("eb")) == PROVEN_OK, "mkdir ea, eb", NULL);
    put("ea" SEP "f", "new");
    put("ea" SEP "d" SEP "g", "G");
    put("eb" SEP "f", "old");
}
static proven_err_t ec_run(proven_allocator_t a) { return each_run_two(a, false); }
static proven_err_t em_run(proven_allocator_t a) { return each_run_two(a, true); }
static void ea_done(void) { PROVEN_TEST_ASSERT(holds("eb" SEP "f", "new") && holds("eb" SEP "d" SEP "g", "G") && names_in("eb") == 2, "_each: done", NULL); }

/* --- remove_tree: "rt/x" --- */
static void rt_setup(void) {
    cleanup("rt");
    PROVEN_TEST_ASSERT(proven_fs_mkdir(g_heap, at("rt")) == PROVEN_OK && proven_fs_mkdir(g_heap, at("rt" SEP "x")) == PROVEN_OK &&
                       proven_fs_mkdir(g_heap, at("rt" SEP "x" SEP "y")) == PROVEN_OK, "mkdir rt", NULL);
    put("rt" SEP "x" SEP "a", "A");
    put("rt" SEP "x" SEP "y" SEP "b", "B");
}
static proven_err_t rt_run(proven_allocator_t a) { return proven_fs_remove_tree(a, at("rt" SEP "x"), NULL); }
static void rt_refused(void) { PROVEN_TEST_ASSERT(there("rt" SEP "x"), "remove_tree: children first, the top still there", NULL); }
static void rt_done(void) { PROVEN_TEST_ASSERT(!there("rt" SEP "x"), "remove_tree: gone", NULL); }

/* --- the trash: "tr/item" (POSIX: the home trash under the test's XDG_DATA_HOME) --- */
static void tr_setup(void) {
    if (!there("tr")) PROVEN_TEST_ASSERT(proven_fs_mkdir(g_heap, at("tr")) == PROVEN_OK, "mkdir tr", NULL);
    put("tr" SEP "item", "trash me");
}
static proven_err_t tr_run(proven_allocator_t a) { return proven_fs_trash(a, at("tr" SEP "item"), NULL); }
static void tr_refused(void) {
    PROVEN_TEST_ASSERT(holds("tr" SEP "item", "trash me"), "trash: the item where it was", NULL);
#if !defined(_WIN32) && !defined(_WIN64)
    PROVEN_TEST_ASSERT(!there("xdg" SEP "Trash" SEP "info") || names_in("xdg" SEP "Trash" SEP "info") == 0, "trash: no reserved .trashinfo left", NULL);
#endif
}
static void tr_done(void) {
    PROVEN_TEST_ASSERT(!there("tr" SEP "item"), "trash: gone", NULL);
#if !defined(_WIN32) && !defined(_WIN64)
    PROVEN_TEST_ASSERT(holds("xdg" SEP "Trash" SEP "files" SEP "item", "trash me") && names_in("xdg" SEP "Trash" SEP "info") == 1,
                       "trash: in files/, one .trashinfo", NULL);
#endif
}

/* --- the trash of a directory, whose directorysizes line is written after it went: "tr/dir" --- */
static void td_setup(void) {
    if (!there("tr")) PROVEN_TEST_ASSERT(proven_fs_mkdir(g_heap, at("tr")) == PROVEN_OK, "mkdir tr", NULL);
    PROVEN_TEST_ASSERT(proven_fs_mkdir(g_heap, at("tr" SEP "dir")) == PROVEN_OK, "mkdir tr/dir", NULL);
    put("tr" SEP "dir" SEP "in", "inside");
}
static proven_err_t td_run(proven_allocator_t a) { return proven_fs_trash(a, at("tr" SEP "dir"), NULL); }
static void td_refused(void) {
    PROVEN_TEST_ASSERT(holds("tr" SEP "dir" SEP "in", "inside"), "trash of a directory: where it was", NULL);
    cleanup("tr" SEP "dir");   /* the next run makes it again */
}
static void td_done(void) {
    PROVEN_TEST_ASSERT(!there("tr" SEP "dir"), "trash of a directory: gone", NULL);
#if !defined(_WIN32) && !defined(_WIN64)
    PROVEN_TEST_ASSERT(holds("xdg" SEP "Trash" SEP "files" SEP "dir" SEP "in", "inside"), "trash of a directory: in files/", NULL);
    /* directorysizes is a cache written after the move: here the allocator refuses it, and it must
     * leave no half-written file. (Its line itself is checked in test_unit_fs_trash.) */
    {
        proven_fs_listing_t l = {0};
        PROVEN_TEST_ASSERT(proven_fs_listing_read(g_heap, at("xdg" SEP "Trash"), 0u, &l) == PROVEN_OK, "list the trash", NULL);
        bool stray = false;
        for (proven_size_t i = 0; i < l.count; ++i) {
            proven_u8str_view_t nm = l.items[i].name;
            if (nm.size > 14 && memcmp(nm.ptr, "directorysizes", 14) == 0) stray = true;
        }
        proven_fs_listing_destroy(g_heap, &l);
        PROVEN_TEST_ASSERT(!stray, "trash of a directory: no half-written directorysizes", NULL);
    }
#endif
}

/* --- trash_each: "te/1", "te/2" --- */
static proven_err_t g_errs[2];
static void te_setup(void) {
    if (!there("te")) PROVEN_TEST_ASSERT(proven_fs_mkdir(g_heap, at("te")) == PROVEN_OK, "mkdir te", NULL);
    if (!there("te" SEP "1")) put("te" SEP "1", "one");
    if (!there("te" SEP "2")) put("te" SEP "2", "two");
}
static proven_err_t te_run(proven_allocator_t a) {
    static char p1[1024], p2[1024];
    snprintf(p1, sizeof p1, "%s" SEP "te" SEP "1", g_root);
    snprintf(p2, sizeof p2, "%s" SEP "te" SEP "2", g_root);
    proven_u8str_view_t two[2] = { sv(p1), sv(p2) };
    proven_size_t done = 0;
    proven_err_t err = proven_fs_trash_each(a, two, 2, NULL, g_errs, &done);
    for (int i = 0; i < 2; ++i)
        PROVEN_TEST_ASSERT(g_errs[i] == PROVEN_OK || g_errs[i] == PROVEN_ERR_NOMEM, "trash_each: each OK or NOMEM", NULL);
    PROVEN_TEST_ASSERT(done == (proven_size_t)(g_errs[0] == PROVEN_OK) + (proven_size_t)(g_errs[1] == PROVEN_OK), "trash_each: the count", NULL);
    return err;
}
static void te_refused(void) {
    PROVEN_TEST_ASSERT((g_errs[0] == PROVEN_OK) == !there("te" SEP "1") && (g_errs[1] == PROVEN_OK) == !there("te" SEP "2"),
                       "trash_each: an item gone exactly when its result is OK", NULL);
}
static void te_done(void) { PROVEN_TEST_ASSERT(!there("te" SEP "1") && !there("te" SEP "2"), "trash_each: both gone", NULL); }

/* --- listing_read and measure_usage of "ct/t" (copy_tree's source) --- */
static void ls_setup(void) { if (!there("ct" SEP "t")) ct_setup(); }
static proven_err_t ls_run(proven_allocator_t a) {
    proven_fs_listing_t l = {0};
    proven_err_t err = proven_fs_listing_read(a, at("ct" SEP "t"), 0u, &l);
    if (err == PROVEN_OK) {
        PROVEN_TEST_ASSERT(l.count == 2, "listing: two entries", NULL);
        proven_fs_listing_destroy(a, &l);
    }
    return err;
}
static void nothing(void) {}
static proven_err_t mu_run(proven_allocator_t a) {
    proven_fs_usage_t u = {0};
    proven_fs_usage_opts_t uo = proven_fs_usage_opts_default();
    proven_err_t err = proven_fs_measure_usage(a, at("ct" SEP "t"), &uo, &u);
    if (err == PROVEN_OK) PROVEN_TEST_ASSERT(u.file_count == 2 && u.logical_bytes == 2, "usage: two files of one byte", NULL);
    return err;
}

/* --- free_name and the receipt's log line --- */
static proven_err_t fn_run(proven_allocator_t a) {
    proven_result_u8str_t r = proven_fs_free_name(a, at("ct" SEP "t"), sv("a"));
    if (r.err == PROVEN_OK) {
        PROVEN_TEST_ASSERT(proven_u8str_view_eq(proven_u8str_as_view(&r.value), sv("a (2)")), "free_name: a (2)", NULL);
        proven_u8str_destroy(a, &r.value);
    }
    return r.err;
}
static proven_err_t lg_run(proven_allocator_t a) {
    proven_u8str_t log = {0};
    proven_fs_op_record_t rec = { .op = PROVEN_FS_OP_MOVE, .src_path = sv("from a"), .dst_path = sv("to b"), .items_affected = 1 };
    proven_err_t err = proven_fs_op_record_append_log(a, &log, &rec);
    proven_u8str_view_t lv = proven_u8str_as_view(&log);
    if (err == PROVEN_OK) PROVEN_TEST_ASSERT(lv.size > 0 && lv.ptr[lv.size - 1] == '\n', "log: one line", NULL);
    proven_u8str_destroy(a, &log);
    return err;
}

int main(void) {
    g_heap = proven_heap_allocator();
    PROVEN_TEST_SUITE("proven_fs under a refusing allocator (RFC-0078 section 10)",
        "Verify copy_file, copy_tree, copy_each, move, move_each, replace_keeping, remove_tree, trash, trash_each, listing_read, measure_usage, free_name and the receipt log line, with the allocator refusing from the n-th request on for every n until they succeed: each refused run is PROVEN_ERR_NOMEM with nothing left allocated and the files as they were; the run that succeeds does what it promises.",
        "Inspect the operation named in the failing check (fs/src/fs_ops.c, fs_trash.c, fs_walk.c): a path that ignores an allocation failure, frees twice, or leaves a staged file or a reserved .trashinfo behind.");

    proven_result_u8str_t usual = proven_fs_temp_dir(g_heap);
    PROVEN_TEST_ASSERT(usual.err == PROVEN_OK, "temp base", NULL);
    proven_result_u8str_t tdir = proven_fs_temp_dir_create(g_heap, proven_u8str_as_view(&usual.value), sv("test_fs_faults_"));
    proven_u8str_destroy(g_heap, &usual.value);
    proven_u8str_view_t rv = proven_u8str_as_view(&tdir.value);
    PROVEN_TEST_ASSERT(tdir.err == PROVEN_OK && rv.size < sizeof g_root, "temp dir", NULL);
    memcpy(g_root, rv.ptr, rv.size);
    g_root[rv.size] = '\0';
#if defined(_WIN32) || defined(_WIN64)
    for (char *c = g_root; *c; ++c) if (*c == '/') *c = '\\';
#else
    PROVEN_TEST_ASSERT(proven_fs_mkdir(g_heap, at("xdg")) == PROVEN_OK && setenv("XDG_DATA_HOME", (const char *)at("xdg").ptr, 1) == 0,
                       "a home trash of the test's own", NULL);
#endif

    const fault_case_t cases[] = {
        { "copy_file", cf_setup, cf_run, cf_refused, cf_done },
        { "copy_tree", ct_setup, ct_run, ct_refused, ct_done },
        { "move", mv_setup, mv_run, mv_refused, mv_done },
        { "replace_keeping", rk_setup, rk_run, rk_refused, rk_done },
        { "copy_each", ea_setup, ec_run, nothing, ea_done },
        { "move_each", ea_setup, em_run, nothing, ea_done },
        { "remove_tree", rt_setup, rt_run, rt_refused, rt_done },
        { "listing_read", ls_setup, ls_run, nothing, nothing },
        { "measure_usage", ls_setup, mu_run, nothing, nothing },
        { "free_name", ls_setup, fn_run, nothing, nothing },
        { "op_record_append_log", nothing, lg_run, nothing, nothing },
    };
    PROVEN_TEST_SECTION("operations", "Verify each operation refused at every allocation, then done.", NULL);
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; ++i) {
        long n = run_faults(&cases[i]);
        printf("[PROVEN][TEST][INFO] %s: refused at each of its %ld requests, then done\n", cases[i].name, n);
    }

    proven_fs_op_opts_t o = { .flags = PROVEN_FS_OP_FORCE_READONLY };
    bool bin = false;
    PROVEN_TEST_ASSERT(proven_fs_mkdir(g_heap, at("tr")) == PROVEN_OK, "mkdir tr", NULL);
    put("tr" SEP "probe", "p");
    PROVEN_TEST_ASSERT(proven_fs_has_trash(g_heap, at("tr" SEP "probe"), &bin) == PROVEN_OK, "has_trash", NULL);
    PROVEN_TEST_SECTION("the trash", "Verify trash and trash_each refused at every allocation leave each item where it was, then done.", NULL);
    if (bin) {
        const fault_case_t tcases[] = {
            { "trash", tr_setup, tr_run, tr_refused, tr_done },
            { "trash of a directory", td_setup, td_run, td_refused, td_done },
            { "trash_each", te_setup, te_run, te_refused, te_done },
        };
        for (size_t i = 0; i < sizeof tcases / sizeof tcases[0]; ++i) {
            long n = run_faults(&tcases[i]);
            printf("[PROVEN][TEST][INFO] %s: refused at each of its %ld requests, then done\n", tcases[i].name, n);
        }
    } else {
        PROVEN_TEST_INFO("the temporary directory has no trash: the trash cases did not run");
    }

    PROVEN_TEST_ASSERT(proven_fs_remove_tree(g_heap, sv(g_root), &o) == PROVEN_OK, "clean up", NULL);
    proven_u8str_destroy(g_heap, &tdir.value);
    PROVEN_TEST_PASS("proven_fs refuses cleanly at every allocation");
    return 0;
}
