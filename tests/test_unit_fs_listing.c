/* SPDX-License-Identifier: MIT */
#include "proven.h"
#include "proven_test.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#if defined(_WIN32) || defined(_WIN64)
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

static proven_allocator_t g_heap;
static char g_root[512];

static proven_u8str_view_t sv(const char *s) {
    return (proven_u8str_view_t){ .ptr = (const proven_byte_t *)s, .size = strlen(s) };
}

static proven_u8str_view_t at(char *buf, const char *rel) {
    snprintf(buf, 1024, "%s/%s", g_root, rel);
    return sv(buf);
}

static bool filter_files_only(void *ctx, const proven_fs_item_t *item) {
    (void)ctx;
    return item->type == PROVEN_FS_TYPE_FILE;
}

int main(void) {
    g_heap = proven_heap_allocator();

    PROVEN_TEST_SUITE("bulk enumeration, OS discovery, scoped tree walking, and usage measurement",
        "Verify proven_fs_roots, proven_fs_known_dir, proven_fs_is_remote, proven_fs_absolute, "
        "single-pass arena/slab listings, index sort/filter, scoped tree walk, and hardlink-dedup usage.",
        "Host environment determines which optional user directories or symlinks exist; hardlink "
        "sub-check skips gracefully if filesystem refuses hardlinks.");

    proven_result_u8str_t usual = proven_fs_temp_dir(g_heap);
    PROVEN_TEST_ASSERT(usual.err == PROVEN_OK, "temp base ok", NULL);
    proven_result_u8str_t tdir = proven_fs_temp_dir_create(g_heap, proven_u8str_as_view(&usual.value), sv("test_fs_listing_"));
    proven_u8str_destroy(g_heap, &usual.value);
    PROVEN_TEST_ASSERT(tdir.err == PROVEN_OK, "temp dir ok", NULL);
    proven_u8str_view_t rv = proven_u8str_as_view(&tdir.value);
    PROVEN_TEST_ASSERT(rv.size < sizeof g_root, "temp path fits", NULL);
    memcpy(g_root, rv.ptr, rv.size);
    g_root[rv.size] = '\0';

    char p1[1024], p2[1024];
    PROVEN_TEST_ASSERT(proven_fs_mkdir(g_heap, at(p1, "tree")) == PROVEN_OK, "mkdir tree", NULL);
    PROVEN_TEST_ASSERT(proven_fs_mkdir(g_heap, at(p1, "tree/sub")) == PROVEN_OK, "mkdir tree/sub", NULL);
    PROVEN_TEST_ASSERT(proven_fs_mkdir(g_heap, at(p1, "tree/empty")) == PROVEN_OK, "mkdir tree/empty", NULL);
    PROVEN_TEST_ASSERT(proven_fs_mkdir(g_heap, at(p1, "outside")) == PROVEN_OK, "mkdir outside", NULL);
    PROVEN_TEST_ASSERT(proven_fs_write_file(g_heap, at(p1, "tree/alpha.txt"), proven_mem_view_from_u8(sv("AAAA"))) == PROVEN_OK,
                       "write alpha.txt", NULL);
    PROVEN_TEST_ASSERT(proven_fs_write_file(g_heap, at(p1, "tree/Beta.bin"), proven_mem_view_from_u8(sv("0123456789"))) == PROVEN_OK,
                       "write Beta.bin", NULL);
    PROVEN_TEST_ASSERT(proven_fs_write_file(g_heap, at(p1, "tree/sub/deep.log"), proven_mem_view_from_u8(sv("DEEPDATA"))) == PROVEN_OK,
                       "write sub/deep.log", NULL);
    PROVEN_TEST_ASSERT(proven_fs_write_file(g_heap, at(p1, "outside/ext.txt"), proven_mem_view_from_u8(sv("EXT"))) == PROVEN_OK,
                       "write outside/ext.txt", NULL);

    PROVEN_TEST_SECTION("OS discovery, remote check, and absolute normalization",
                        "Verify roots enumeration, known dirs, non-blocking is_remote, and lexical absolute.", NULL);
    proven_fs_root_list_t roots = {0};
    PROVEN_TEST_ASSERT(proven_fs_roots(g_heap, &roots) == PROVEN_OK && roots.count >= 1u,
                       "roots returns at least one entry", NULL);
    PROVEN_TEST_ASSERT(roots.items[0].path.size > 0u, "first root path non-empty", NULL);
    proven_fs_roots_destroy(g_heap, &roots);

    proven_result_u8str_t ktmp = proven_fs_known_dir(g_heap, PROVEN_FS_KNOWN_TEMP);
    PROVEN_TEST_ASSERT(ktmp.err == PROVEN_OK && proven_u8str_as_view(&ktmp.value).size > 0u,
                       "known_dir TEMP ok", NULL);
    proven_u8str_destroy(g_heap, &ktmp.value);

    proven_result_u8str_t khome = proven_fs_known_dir(g_heap, PROVEN_FS_KNOWN_HOME);
    PROVEN_TEST_ASSERT(khome.err == PROVEN_OK || khome.err == PROVEN_ERR_NOT_FOUND,
                       "known_dir HOME valid result", NULL);
    if (khome.err == PROVEN_OK) proven_u8str_destroy(g_heap, &khome.value);

    bool remote = true;
    PROVEN_TEST_ASSERT(proven_fs_is_remote(g_heap, sv(g_root), &remote) == PROVEN_OK,
                       "is_remote local temp succeeds", NULL);
    (void)remote;

    proven_result_u8str_t ab = proven_fs_absolute(g_heap, sv("./nonexistent_a/../target_b/item.txt"));
    PROVEN_TEST_ASSERT(ab.err == PROVEN_OK && proven_path_is_absolute(proven_u8str_as_view(&ab.value), PROVEN_PATH_STYLE_HOST),
                       "absolute produces normalized absolute path", NULL);
    proven_u8str_destroy(g_heap, &ab.value);

    PROVEN_TEST_SECTION("single-pass listings, arena backing, and index sorting/filtering",
                        "Verify listing_read, _dirh, _scoped, _arena, and sort/filter index helpers.", NULL);
    proven_fs_listing_t list = {0};
    PROVEN_TEST_ASSERT(proven_fs_listing_read(g_heap, at(p1, "tree"), PROVEN_FS_DIR_OPT_ALL, &list) == PROVEN_OK &&
                       list.count == 4u, "listing_read finds 4 entries", NULL);

    proven_size_t order[8];
    proven_size_t n_ord = 0u;
    PROVEN_TEST_ASSERT(proven_fs_listing_sort_indices(&list,
                           (proven_fs_sort_opts_t){ .key = PROVEN_FS_SORT_NAME_CI, .folders_first = true },
                           order, 8u, &n_ord) == PROVEN_OK && n_ord == 4u,
                       "sort_indices folders_first + NAME_CI ok", NULL);
    PROVEN_TEST_ASSERT(list.items[order[0]].type == PROVEN_FS_TYPE_DIR &&
                       list.items[order[1]].type == PROVEN_FS_TYPE_DIR &&
                       list.items[order[2]].type == PROVEN_FS_TYPE_FILE,
                       "folders sorted before files", NULL);
    PROVEN_TEST_ASSERT(proven_u8str_view_eq(list.items[order[2]].name, sv("alpha.txt")) &&
                       proven_u8str_view_eq(list.items[order[3]].name, sv("Beta.bin")),
                       "case-insensitive alphabetical order", NULL);
    PROVEN_TEST_ASSERT((list.items[order[2]].present & PROVEN_FS_ITEM_HAS_SIZE) && list.items[order[2]].size == 4u &&
                       (list.items[order[3]].present & PROVEN_FS_ITEM_HAS_SIZE) && list.items[order[3]].size == 10u,
                       "item sizes populated in single pass", NULL);

    PROVEN_TEST_ASSERT(proven_fs_listing_sort_indices(&list,
                           (proven_fs_sort_opts_t){ .key = PROVEN_FS_SORT_SIZE, .descending = true },
                           order, 8u, &n_ord) == PROVEN_OK &&
                       proven_u8str_view_eq(list.items[order[0]].name, sv("Beta.bin")),
                       "sort by descending size puts Beta.bin first", NULL);

    PROVEN_TEST_ASSERT(proven_fs_listing_filter_indices(&list, filter_files_only, NULL, order, 8u, &n_ord) == PROVEN_OK &&
                       n_ord == 2u, "filter_indices returns 2 regular files", NULL);
    proven_fs_listing_destroy(g_heap, &list);

    proven_byte_t arena_mem[16384];
    proven_arena_t arena = proven_arena_create((proven_mem_mut_t){ .ptr = arena_mem, .size = sizeof arena_mem });
    proven_fs_listing_t alist = {0};
    PROVEN_TEST_ASSERT(proven_fs_listing_read_arena(&arena, at(p1, "tree"),
                           PROVEN_FS_DIR_OPT_TIMES | PROVEN_FS_DIR_OPT_SIZE, &alist) == PROVEN_OK &&
                       alist.arena_backed && alist.count == 4u,
                       "listing_read_arena packs into caller arena", NULL);
    proven_fs_listing_destroy(g_heap, &alist);
    proven_arena_reset(&arena);

    proven_result_dirh_t dh = proven_fs_dirh_open(g_heap, at(p1, "tree"));
    PROVEN_TEST_ASSERT(dh.err == PROVEN_OK, "dirh_open ok", NULL);
    PROVEN_TEST_ASSERT(proven_fs_listing_read_dirh(g_heap, dh.value, PROVEN_FS_DIR_OPT_SIZE, &list) == PROVEN_OK &&
                       list.count == 4u, "listing_read_dirh ok", NULL);
    proven_fs_listing_destroy(g_heap, &list);
    proven_fs_dirh_close(dh.value);

    proven_fs_policy_t pol = proven_fs_policy_strict(PROVEN_FS_ALLOW_ALL);
    pol.rules &= ~(PROVEN_FS_RULE_NO_HARDLINKED_FILES | PROVEN_FS_RULE_EXACT_CASE);
    proven_result_scope_t sr = proven_fs_scope_open(g_heap, at(p1, "tree"), pol);
    PROVEN_TEST_ASSERT(sr.err == PROVEN_OK, "scope_open tree ok", NULL);
    proven_fs_scope_t scope = sr.value;
    proven_fs_deny_reason_t deny = {0};

    PROVEN_TEST_ASSERT(proven_fs_listing_read_scoped(g_heap, &scope, sv("sub"), PROVEN_FS_DIR_OPT_SIZE, &list, &deny) == PROVEN_OK &&
                       list.count == 1u && proven_u8str_view_eq(list.items[0].name, sv("deep.log")),
                       "listing_read_scoped sub ok", NULL);
    proven_fs_listing_destroy(g_heap, &list);

    PROVEN_TEST_SECTION("scoped tree walk with skip_subtree, symlinks, and cancellation",
                        "Verify pre-order scoped walk, depth control, skip_subtree, symlink skip, and cancel.", NULL);
    bool have_slink = (proven_fs_symlink(g_heap, at(p1, "outside"), at(p2, "tree/outlink")) == PROVEN_OK);

    proven_fs_tree_walk_opts_t wopts = proven_fs_tree_walk_opts_default();
    proven_result_tree_walk_t wr = proven_fs_tree_walk_open_scoped(g_heap, &scope, sv("."), &wopts, &deny);
    PROVEN_TEST_ASSERT(wr.err == PROVEN_OK, "tree_walk_open_scoped ok", NULL);

    proven_size_t seen_items = 0u;
    bool saw_deep = false;
    bool saw_ext = false;
    proven_fs_item_t wi;
    proven_err_t we;
    while ((we = proven_fs_tree_walk_next(&wr.value, &wi)) == PROVEN_OK) {
        seen_items++;
        if (proven_u8str_view_eq(wi.name, sv("deep.log"))) saw_deep = true;
        if (proven_u8str_view_eq(wi.name, sv("ext.txt"))) saw_ext = true;
    }
    PROVEN_TEST_ASSERT(we == PROVEN_ERR_EOF, "tree walk finishes with EOF", NULL);
    PROVEN_TEST_ASSERT(saw_deep && !saw_ext && seen_items >= 5u,
                       "tree walk visits sub/deep.log without descending into symlink outlink", NULL);
    proven_fs_tree_walk_close(&wr.value);

    wr = proven_fs_tree_walk_open_scoped(g_heap, &scope, sv("."), &wopts, &deny);
    PROVEN_TEST_ASSERT(wr.err == PROVEN_OK, "second tree walk open ok", NULL);
    bool skipped_deep = true;
    while ((we = proven_fs_tree_walk_next(&wr.value, &wi)) == PROVEN_OK) {
        if (wi.type == PROVEN_FS_TYPE_DIR && proven_u8str_view_eq(wi.name, sv("sub"))) {
            proven_fs_tree_walk_skip_subtree(&wr.value);
        }
        if (proven_u8str_view_eq(wi.name, sv("deep.log"))) skipped_deep = false;
    }
    PROVEN_TEST_ASSERT(we == PROVEN_ERR_EOF && skipped_deep,
                       "skip_subtree prevents entering sub", NULL);
    proven_fs_tree_walk_close(&wr.value);

    volatile bool cancel = true;
    wopts.cancel = &cancel;
    wr = proven_fs_tree_walk_open_scoped(g_heap, &scope, sv("."), &wopts, &deny);
    PROVEN_TEST_ASSERT(wr.err == PROVEN_OK, "canceled walk opens", NULL);
    PROVEN_TEST_ASSERT(proven_fs_tree_walk_next(&wr.value, &wi) == PROVEN_ERR_CANCELLED,
                       "tree_walk_next honors cancel flag", NULL);
    proven_fs_tree_walk_close(&wr.value);

    PROVEN_TEST_SECTION("subtree usage measurement and hardlink deduplication",
                        "Verify single-file usage, directory totals, COUNT_HARDLINKS_ONCE, and cancellation.", NULL);
    proven_fs_usage_opts_t uopts = proven_fs_usage_opts_default();
    proven_fs_usage_t usage = {0};
    PROVEN_TEST_ASSERT(proven_fs_measure_usage(g_heap, at(p1, "tree/Beta.bin"), &uopts, &usage) == PROVEN_OK &&
                       usage.file_count == 1u && usage.logical_bytes == 10u,
                       "single-file measure_usage exact", NULL);

    bool have_hl = (proven_fs_link(g_heap, at(p1, "tree/Beta.bin"), at(p2, "tree/sub/Beta_hl.bin")) == PROVEN_OK);
    PROVEN_TEST_ASSERT(proven_fs_measure_usage_scoped(g_heap, &scope, sv("."), &uopts, &usage, &deny) == PROVEN_OK,
                       "scoped measure_usage with COUNT_HARDLINKS_ONCE ok", NULL);
    PROVEN_TEST_ASSERT(usage.file_count == 3u && usage.logical_bytes == 22u && usage.dir_count >= 2u,
                       "hardlink deduplication counts 3 unique files and 22 bytes", NULL);

    if (have_hl) {
        uopts.flags = PROVEN_FS_USAGE_NONE;
        PROVEN_TEST_ASSERT(proven_fs_measure_usage_scoped(g_heap, &scope, sv("."), &uopts, &usage, &deny) == PROVEN_OK &&
                           usage.file_count == 4u && usage.logical_bytes == 32u,
                           "without COUNT_HARDLINKS_ONCE counts hardlink bytes twice", NULL);
    }

    volatile bool ucancel = true;
    uopts = proven_fs_usage_opts_default();
    uopts.cancel = &ucancel;
    PROVEN_TEST_ASSERT(proven_fs_measure_usage_scoped(g_heap, &scope, sv("."), &uopts, &usage, &deny) == PROVEN_OK &&
                       usage.canceled, "measure_usage reports canceled gracefully", NULL);

    proven_fs_scope_close(&scope);

    /* A name that is not text: the whole call fails, or the entry is left out and counted. */
    PROVEN_TEST_ASSERT(proven_fs_mkdir(g_heap, at(p1, "bad")) == PROVEN_OK &&
                       proven_fs_write_file(g_heap, at(p2, "bad/good"), (proven_mem_view_t){0}) == PROVEN_OK, "a directory for bad names", NULL);
    {
        bool made = false;
#if defined(_WIN32) || defined(_WIN64)
        wchar_t w[1100];
        int wn = MultiByteToWideChar(CP_UTF8, 0, (const char *)at(p1, "bad/").ptr, -1, w, 1090);
        PROVEN_TEST_ASSERT(wn > 0, "wide path", NULL);
        w[wn - 1] = 0xD800; w[wn] = L'x'; w[wn + 1] = 0;   /* half of a surrogate pair */
        HANDLE bh = CreateFileW(w, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
        made = bh != INVALID_HANDLE_VALUE;
        if (made) CloseHandle(bh);
#else
        FILE *bf = fopen((const char *)at(p1, "bad/\xff\xfe").ptr, "wb");
        made = bf != NULL;
        if (bf) fclose(bf);
#endif
        if (made) {
            const proven_u32 skip = PROVEN_FS_DIR_OPT_SKIP_BAD_NAMES;
            proven_fs_listing_t l = {0};
            PROVEN_TEST_ASSERT(proven_fs_listing_read(g_heap, at(p1, "bad"), PROVEN_FS_DIR_OPT_ALL, &l) == PROVEN_ERR_INVALID_ENCODING && !l.internal,
                               "a bad name fails the listing, OPT_ALL included", NULL);
            PROVEN_TEST_ASSERT(proven_fs_listing_read(g_heap, at(p1, "bad"), skip | PROVEN_FS_DIR_OPT_SIZE, &l) == PROVEN_OK && l.count == 1 && l.bad_names == 1 &&
                               proven_u8str_view_eq(l.items[0].name, sv("good")) && (l.items[0].present & PROVEN_FS_ITEM_HAS_SIZE), "left out and counted, the rest there", NULL);
            proven_fs_listing_destroy(g_heap, &l);
            PROVEN_TEST_ASSERT(l.bad_names == 0, "destroy zeroes the count", NULL);
            proven_result_dirh_t bd = proven_fs_dirh_open(g_heap, at(p1, "bad"));
            PROVEN_TEST_ASSERT(bd.err == PROVEN_OK && proven_fs_listing_read_dirh(g_heap, bd.value, skip, &l) == PROVEN_OK && l.count == 1 && l.bad_names == 1, "by handle", NULL);
            proven_fs_listing_destroy(g_heap, &l);
            proven_fs_dirh_close(bd.value);
            _Alignas(16) static proven_byte_t mem[65536];
            proven_arena_t ba = proven_arena_create((proven_mem_mut_t){ .ptr = mem, .size = sizeof mem });
            PROVEN_TEST_ASSERT(proven_fs_listing_read_arena(&ba, at(p1, "bad"), 0u, &l) == PROVEN_ERR_INVALID_ENCODING, "arena: fails", NULL);
            PROVEN_TEST_ASSERT(proven_fs_listing_read_arena(&ba, at(p1, "bad"), skip, &l) == PROVEN_OK && l.count == 1 && l.bad_names == 1, "arena: left out", NULL);
        } else {
            PROVEN_TEST_INFO("this file system takes no name that is not text: the bad_names checks did not run");
        }
#if defined(_WIN32) || defined(_WIN64)
        if (made) (void)DeleteFileW(w);
#else
        if (made) (void)remove((const char *)at(p1, "bad/\xff\xfe").ptr);
#endif
    }
    (void)proven_fs_remove(g_heap, at(p2, "bad/good"));
    (void)proven_fs_rmdir(g_heap, at(p1, "bad"));

    if (have_slink) (void)proven_fs_remove(g_heap, at(p1, "tree/outlink"));
    if (have_hl) (void)proven_fs_remove(g_heap, at(p1, "tree/sub/Beta_hl.bin"));
    (void)proven_fs_remove(g_heap, at(p1, "tree/sub/deep.log"));
    (void)proven_fs_rmdir(g_heap, at(p1, "tree/sub"));
    (void)proven_fs_rmdir(g_heap, at(p1, "tree/empty"));
    (void)proven_fs_remove(g_heap, at(p1, "tree/alpha.txt"));
    (void)proven_fs_remove(g_heap, at(p1, "tree/Beta.bin"));
    (void)proven_fs_rmdir(g_heap, at(p1, "tree"));
    (void)proven_fs_remove(g_heap, at(p1, "outside/ext.txt"));
    (void)proven_fs_rmdir(g_heap, at(p1, "outside"));
    (void)proven_fs_rmdir(g_heap, sv(g_root));
    proven_u8str_destroy(g_heap, &tdir.value);

    PROVEN_TEST_PASS("fs_walk bulk listing, discovery, scoped walk, and usage ok");
    return 0;
}
