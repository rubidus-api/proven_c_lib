/* SPDX-License-Identifier: MIT */
#include "proven.h"
#include "proven_test.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static proven_allocator_t g_heap;
static char g_root[512];

static proven_u8str_view_t sv(const char *s) {
    return (proven_u8str_view_t){ .ptr = (const proven_byte_t *)s, .size = strlen(s) };
}

static proven_u8str_view_t at(char *buf, const char *rel) {
    snprintf(buf, 1024, "%s/%s", g_root, rel);
    return sv(buf);
}

int main(void) {
    g_heap = proven_heap_allocator();

    PROVEN_TEST_SUITE("path aliasing, canonical identity, scoped access, and multi-root sandbox",
        "Verify object ID, hardlink/symlink isolation, policy rules, scoped ops, and sandbox allow/deny resolution.",
        "Symlink escape sub-checks skip symlink creation cleanly if the host denies symlink privilege.");

    proven_result_u8str_t usual = proven_fs_temp_dir(g_heap);
    PROVEN_TEST_ASSERT(usual.err == PROVEN_OK, "temp base ok", NULL);
    proven_result_u8str_t tdir = proven_fs_temp_dir_create(g_heap, proven_u8str_as_view(&usual.value), sv("test_fs_scope_"));
    proven_u8str_destroy(g_heap, &usual.value);
    PROVEN_TEST_ASSERT(tdir.err == PROVEN_OK, "temp dir ok", NULL);
    proven_u8str_view_t rv = proven_u8str_as_view(&tdir.value);
    PROVEN_TEST_ASSERT(rv.size < sizeof g_root, "temp path fits", NULL);
    memcpy(g_root, rv.ptr, rv.size);
    g_root[rv.size] = '\0';

    char p1[1024], p2[1024], p3[1024];
    PROVEN_TEST_ASSERT(proven_fs_mkdir(g_heap, at(p1, "outside")) == PROVEN_OK, "mkdir outside", NULL);
    PROVEN_TEST_ASSERT(proven_fs_mkdir(g_heap, at(p1, "ws")) == PROVEN_OK, "mkdir ws", NULL);
    PROVEN_TEST_ASSERT(proven_fs_write_file(g_heap, at(p1, "outside/secret.txt"), proven_mem_view_from_u8(sv("OUTSIDE"))) == PROVEN_OK,
                       "write outside secret", NULL);
    PROVEN_TEST_ASSERT(proven_fs_write_file(g_heap, at(p1, "ws/hello.txt"), proven_mem_view_from_u8(sv("HELLO"))) == PROVEN_OK,
                       "write ws hello", NULL);

    PROVEN_TEST_SECTION("canonical object identity and same_object",
                        "Verify obj_id comparisons, hardlink equivalence, and final canonical names.", NULL);
    proven_fs_obj_id_t id_sec = {0}, id_hel = {0};
    PROVEN_TEST_ASSERT(proven_fs_obj_id_path(g_heap, at(p1, "outside/secret.txt"), &id_sec) == PROVEN_OK, "obj_id secret", NULL);
    PROVEN_TEST_ASSERT(proven_fs_obj_id_path(g_heap, at(p1, "ws/hello.txt"), &id_hel) == PROVEN_OK, "obj_id hello", NULL);
    PROVEN_TEST_ASSERT(!proven_fs_obj_id_eq(id_sec, id_hel), "distinct objects differ", NULL);

    bool same = false;
    PROVEN_TEST_ASSERT(proven_fs_same_path_object(g_heap, at(p1, "outside/secret.txt"), at(p2, "ws/hello.txt"), &same) == PROVEN_OK && !same,
                       "same_path_object distinct", NULL);

    bool have_hardlink = (proven_fs_link(g_heap, at(p1, "outside/secret.txt"), at(p2, "ws/hl_secret.txt")) == PROVEN_OK);
    if (have_hardlink) {
        PROVEN_TEST_ASSERT(proven_fs_same_path_object(g_heap, at(p1, "outside/secret.txt"), at(p2, "ws/hl_secret.txt"), &same) == PROVEN_OK && same,
                           "hardlink shares object identity", NULL);
        proven_result_file_t fa = proven_fs_open(g_heap, at(p1, "outside/secret.txt"), PROVEN_FS_READ);
        proven_result_file_t fb = proven_fs_open(g_heap, at(p1, "ws/hl_secret.txt"), PROVEN_FS_READ);
        PROVEN_TEST_ASSERT(fa.err == PROVEN_OK && fb.err == PROVEN_OK, "open both for same_object", NULL);
        PROVEN_TEST_ASSERT(proven_fs_same_object(g_heap, fa.value, fb.value, &same) == PROVEN_OK && same,
                           "handle same_object matches", NULL);
        (void)proven_fs_close(fa.value);
        (void)proven_fs_close(fb.value);
    }

    proven_result_u8str_t can = proven_fs_canonical(g_heap, NULL, at(p1, "ws/../ws/hello.txt"));
    PROVEN_TEST_ASSERT(can.err == PROVEN_OK, "canonical unscoped ok", NULL);
    proven_u8str_destroy(g_heap, &can.value);

    PROVEN_TEST_SECTION("strict scoped confinement and adversarial bypass refusals",
                        "Verify traversal, dotdot escape, capability, ADS/DOS/trailing-dot, hardlink, and owner-only guards.", NULL);
    proven_fs_policy_t pol = proven_fs_policy_strict(PROVEN_FS_ALLOW_ALL);
    proven_result_scope_t sr = proven_fs_scope_open(g_heap, at(p1, "ws"), pol);
    PROVEN_TEST_ASSERT(sr.err == PROVEN_OK, "scope_open strict ok", NULL);
    proven_fs_scope_t scope = sr.value;
    PROVEN_TEST_ASSERT(proven_fs_scope_root_id(&scope).volume_id != 0 || proven_fs_scope_root_id(&scope).file_id_lo != 0,
                       "scope root_id populated", NULL);
    PROVEN_TEST_ASSERT(proven_fs_scope_policy(&scope).rules == pol.rules, "scope policy matches", NULL);

    proven_fs_deny_reason_t deny = {0};
    proven_result_dirh_t wrap_dh = proven_fs_dirh_open(g_heap, at(p1, "ws"));
    PROVEN_TEST_ASSERT(wrap_dh.err == PROVEN_OK, "dirh for from_dirh", NULL);
    proven_result_scope_t sr_ro = proven_fs_scope_from_dirh(
        wrap_dh.value, proven_fs_policy_strict(PROVEN_FS_ALLOW_READ | PROVEN_FS_ALLOW_TRAVERSE));
    proven_fs_dirh_close(wrap_dh.value);
    PROVEN_TEST_ASSERT(sr_ro.err == PROVEN_OK, "scope_from_dirh ok", NULL);
    PROVEN_TEST_ASSERT(proven_fs_scope_open_file(&sr_ro.value, sv("hello.txt"), PROVEN_FS_WRITE, &deny).err == PROVEN_ERR_PERMISSION &&
                       deny.kind == PROVEN_FS_DENY_CAPABILITY, "read-only scope denies write", NULL);
    proven_fs_scope_close(&sr_ro.value);

    PROVEN_TEST_ASSERT(proven_fs_scope_open_file(&scope, sv("../outside/secret.txt"), PROVEN_FS_READ, &deny).err == PROVEN_ERR_PERMISSION &&
                       deny.kind == PROVEN_FS_DENY_ESCAPE_OR_DOTDOT, "dotdot blocked", NULL);
    PROVEN_TEST_ASSERT(proven_fs_scope_open_file(&scope, sv("/etc/passwd"), PROVEN_FS_READ, &deny).err == PROVEN_ERR_PERMISSION &&
                       deny.kind == PROVEN_FS_DENY_ESCAPE_OR_DOTDOT, "absolute escape blocked", NULL);
    PROVEN_TEST_ASSERT(proven_fs_scope_open_file(&scope, sv("hello.txt:stream"), PROVEN_FS_READ, &deny).err == PROVEN_ERR_INVALID_ARG &&
                       deny.kind == PROVEN_FS_DENY_ADS, "ADS blocked", NULL);
    PROVEN_TEST_ASSERT(proven_fs_scope_open_file(&scope, sv("bad.txt."), PROVEN_FS_READ, &deny).err == PROVEN_ERR_INVALID_ARG &&
                       deny.kind == PROVEN_FS_DENY_TRAILING_DOT_SPACE, "trailing dot blocked", NULL);
    PROVEN_TEST_ASSERT(proven_fs_scope_open_file(&scope, sv("CON.txt"), PROVEN_FS_READ, &deny).err == PROVEN_ERR_INVALID_ARG &&
                       deny.kind == PROVEN_FS_DENY_RESERVED_DOS, "DOS reserved blocked", NULL);

    if (have_hardlink) {
        PROVEN_TEST_ASSERT(proven_fs_scope_open_file(&scope, sv("hl_secret.txt"), PROVEN_FS_READ | PROVEN_FS_WRITE | PROVEN_FS_TRUNC, &deny).err == PROVEN_ERR_PERMISSION &&
                           deny.kind == PROVEN_FS_DENY_MULTI_HARDLINK, "hardlinked file refused without truncating", NULL);
        proven_result_u8str_t intact = proven_fs_read_all_u8str(g_heap, at(p1, "outside/secret.txt"));
        PROVEN_TEST_ASSERT(intact.err == PROVEN_OK && proven_u8str_view_eq(proven_u8str_as_view(&intact.value), sv("OUTSIDE")),
                           "outside hardlink target untouched", NULL);
        proven_u8str_destroy(g_heap, &intact.value);
    }

    PROVEN_TEST_ASSERT(proven_fs_scope_mkdir(&scope, sv("sub/deep"), true, &deny) == PROVEN_OK, "recursive mkdir inside scope", NULL);
    proven_result_file_t cf = proven_fs_scope_open_file(&scope, sv("sub/deep/item.txt"),
                                                        PROVEN_FS_READ | PROVEN_FS_WRITE | PROVEN_FS_CREATE_NEW, &deny);
    PROVEN_TEST_ASSERT(cf.err == PROVEN_OK, "create file in scope", NULL);
    PROVEN_TEST_ASSERT(proven_fs_write_all(cf.value, proven_mem_view_from_u8(sv("DATA"))) == PROVEN_OK && proven_fs_close(cf.value) == PROVEN_OK,
                       "write scoped file", NULL);

    proven_fs_stat_t st = {0};
    PROVEN_TEST_ASSERT(proven_fs_scope_stat(&scope, sv("sub/deep/item.txt"), &st, &deny) == PROVEN_OK && st.size == 4u,
                       "scope_stat ok", NULL);
    PROVEN_TEST_ASSERT(proven_fs_scope_chmod(&scope, sv("sub/deep/item.txt"), (proven_fs_perms_t)0600u, &deny) == PROVEN_OK,
                       "scope_chmod ok", NULL);
    PROVEN_TEST_ASSERT(proven_fs_scope_rename(&scope, sv("sub/deep/item.txt"), sv("sub/deep/renamed.txt"), false, &deny) == PROVEN_OK,
                       "scope_rename ok", NULL);

    proven_result_u8str_t scanon = proven_fs_canonical(g_heap, &scope, sv("sub/deep/renamed.txt"));
    PROVEN_TEST_ASSERT(scanon.err == PROVEN_OK, "scoped canonical ok", NULL);
    proven_u8str_destroy(g_heap, &scanon.value);

    proven_result_dirh_t sdir = proven_fs_scope_open_dir(&scope, sv("sub/deep"), &deny);
    PROVEN_TEST_ASSERT(sdir.err == PROVEN_OK, "scope_open_dir ok", NULL);
    proven_result_u8str_t dfname = proven_fs_dirh_final_name(g_heap, sdir.value);
    PROVEN_TEST_ASSERT(dfname.err == PROVEN_OK, "dirh_final_name ok", NULL);
    proven_u8str_destroy(g_heap, &dfname.value);
    proven_fs_dirh_close(sdir.value);

    /* Symlink confinement checks when host allows creating symlinks. */
    if (proven_fs_symlink(g_heap, at(p1, "outside"), at(p2, "ws/dlink")) == PROVEN_OK) {
        PROVEN_TEST_ASSERT(proven_fs_scope_open_dir(&scope, sv("dlink"), &deny).err == PROVEN_ERR_IS_LINK &&
                           deny.kind == PROVEN_FS_DENY_SYMLINK_OR_REPARSE, "scope_open_dir blocks symlink", NULL);
        PROVEN_TEST_ASSERT(proven_fs_scope_open_file(&scope, sv("dlink/secret.txt"), PROVEN_FS_READ, &deny).err == PROVEN_ERR_IS_LINK &&
                           deny.kind == PROVEN_FS_DENY_SYMLINK_OR_REPARSE, "scope_open_file blocks dir symlink", NULL);
        (void)proven_fs_remove(g_heap, at(p2, "ws/dlink"));
    }

    /* Logical dotdot inside scope when NO_PARENT_DOTDOT is cleared: inside allowed, escape blocked. */
    proven_fs_policy_t dot_pol = proven_fs_policy_strict(PROVEN_FS_ALLOW_ALL);
    dot_pol.rules &= ~PROVEN_FS_RULE_NO_PARENT_DOTDOT;
    proven_result_scope_t sr_dot = proven_fs_scope_open(g_heap, at(p1, "ws"), dot_pol);
    PROVEN_TEST_ASSERT(sr_dot.err == PROVEN_OK, "scope without NO_PARENT_DOTDOT", NULL);
    PROVEN_TEST_ASSERT(proven_fs_scope_stat(&sr_dot.value, sv("sub/../hello.txt"), &st, &deny) == PROVEN_OK,
                       "in-scope dotdot permitted when rule disabled", NULL);
    PROVEN_TEST_ASSERT(proven_fs_scope_stat(&sr_dot.value, sv("sub/../../outside/secret.txt"), &st, &deny) == PROVEN_ERR_PERMISSION &&
                       deny.kind == PROVEN_FS_DENY_ESCAPE_OR_DOTDOT, "root escape still blocked", NULL);
    proven_fs_scope_close(&sr_dot.value);

    PROVEN_TEST_SECTION("multi-root sandbox allow/deny and alias resistance",
                        "Verify allow-list specificity and deny-list obj_id alias rejection.", NULL);
    PROVEN_TEST_ASSERT(proven_fs_write_file(g_heap, at(p1, "ws/secret.key"), proven_mem_view_from_u8(sv("KEY"))) == PROVEN_OK,
                       "write ws/secret.key", NULL);
    bool have_key_hl = (proven_fs_link(g_heap, at(p1, "ws/secret.key"), at(p2, "ws/sub/key_alias.txt")) == PROVEN_OK);

    proven_fs_sandbox_t sb = {0};
    PROVEN_TEST_ASSERT(proven_fs_sandbox_init(&sb, g_heap) == PROVEN_OK, "sandbox_init ok", NULL);
    proven_fs_policy_t sb_pol = proven_fs_policy_strict(PROVEN_FS_ALLOW_ALL);
    sb_pol.rules &= ~PROVEN_FS_RULE_NO_HARDLINKED_FILES; /* let sandbox deny_list catch alias via obj_id */
    PROVEN_TEST_ASSERT(proven_fs_sandbox_allow(&sb, at(p1, "ws"), sb_pol) == PROVEN_OK, "sandbox_allow ws", NULL);
    PROVEN_TEST_ASSERT(proven_fs_sandbox_deny(&sb, at(p1, "ws/secret.key")) == PROVEN_OK, "sandbox_deny secret.key", NULL);
    PROVEN_TEST_ASSERT(proven_fs_sandbox_scope(&sb, 0) != NULL && proven_fs_sandbox_scope(&sb, 1) == NULL,
                       "sandbox_scope accessor", NULL);

    proven_size_t idx = 99u;
    proven_u8str_t rel_out = {0};
    PROVEN_TEST_ASSERT(proven_fs_sandbox_resolve(&sb, at(p1, "ws/hello.txt"), &idx, &rel_out, &deny) == PROVEN_OK &&
                       idx == 0u && proven_u8str_view_eq(proven_u8str_as_view(&rel_out), sv("hello.txt")),
                       "sandbox resolves allowed path", NULL);
    proven_u8str_destroy(g_heap, &rel_out);

    PROVEN_TEST_ASSERT(proven_fs_sandbox_resolve(&sb, at(p1, "outside/secret.txt"), &idx, &rel_out, &deny) == PROVEN_ERR_PERMISSION &&
                       deny.kind == PROVEN_FS_DENY_OUTSIDE_SANDBOX, "sandbox rejects outside path", NULL);
    PROVEN_TEST_ASSERT(proven_fs_sandbox_resolve(&sb, at(p1, "ws/secret.key"), &idx, &rel_out, &deny) == PROVEN_ERR_PERMISSION &&
                       deny.kind == PROVEN_FS_DENY_DENY_LIST, "sandbox rejects denied path", NULL);
    if (have_key_hl) {
        PROVEN_TEST_ASSERT(proven_fs_sandbox_resolve(&sb, at(p1, "ws/sub/key_alias.txt"), &idx, &rel_out, &deny) == PROVEN_ERR_PERMISSION &&
                           deny.kind == PROVEN_FS_DENY_DENY_LIST, "sandbox rejects hardlink alias of denied obj_id", NULL);
        (void)proven_fs_remove(g_heap, at(p3, "ws/sub/key_alias.txt"));
    }
    proven_fs_sandbox_destroy(&sb);

    PROVEN_TEST_ASSERT(proven_fs_scope_remove(&scope, sv("sub/deep/renamed.txt"), PROVEN_FS_TYPE_FILE, &deny) == PROVEN_OK,
                       "scope_remove file", NULL);
    PROVEN_TEST_ASSERT(proven_fs_scope_remove(&scope, sv("sub/deep"), PROVEN_FS_TYPE_DIR, &deny) == PROVEN_OK,
                       "scope_remove deep dir", NULL);
    proven_fs_scope_close(&scope);

    (void)proven_fs_remove(g_heap, at(p1, "ws/secret.key"));
    if (have_hardlink) (void)proven_fs_remove(g_heap, at(p1, "ws/hl_secret.txt"));
    (void)proven_fs_remove(g_heap, at(p1, "ws/hello.txt"));
    (void)proven_fs_rmdir(g_heap, at(p1, "ws/sub"));
    (void)proven_fs_rmdir(g_heap, at(p1, "ws"));
    (void)proven_fs_remove(g_heap, at(p1, "outside/secret.txt"));
    (void)proven_fs_rmdir(g_heap, at(p1, "outside"));
    (void)proven_fs_rmdir(g_heap, sv(g_root));
    proven_u8str_destroy(g_heap, &tdir.value);

    PROVEN_TEST_PASS("fs scope and alias confinement ok");
    return 0;
}
