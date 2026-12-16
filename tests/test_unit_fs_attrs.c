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

static proven_u8str_view_t at(char *buf, const char *name) {
    snprintf(buf, 1024, "%s/%s", g_root, name);
    return sv(buf);
}

int main(void) {
    g_heap = proven_heap_allocator();

    PROVEN_TEST_SUITE("fs-attrs, readlink, statfs, fchmod, owner_only_at, NO_SPACE",
        "Verify handle permissions, OS attribute bits, symlink target inspection, volume space, owner_only_at, and PROVEN_ERR_NO_SPACE.",
        "Symlink refusal tests skip symlink creation if the host OS denies symlink privilege.");

    PROVEN_TEST_SECTION("PROVEN_ERR_NO_SPACE error catalog", "Verify error name, message, and PROVEN_ERR_LAST bound.", NULL);
    const char *ename = proven_err_name(PROVEN_ERR_NO_SPACE);
    const char *emsg = proven_err_message(PROVEN_ERR_NO_SPACE);
    PROVEN_TEST_ASSERT(ename && strcmp(ename, "PROVEN_ERR_NO_SPACE") == 0, "err_name NO_SPACE", ename);
    PROVEN_TEST_ASSERT(emsg && emsg[0] != '\0', "err_message NO_SPACE non-empty", NULL);
    PROVEN_TEST_ASSERT(PROVEN_ERR_NO_SPACE <= PROVEN_ERR_LAST, "NO_SPACE within PROVEN_ERR_LAST", NULL);

    proven_result_u8str_t usual = proven_fs_temp_dir(g_heap);
    PROVEN_TEST_ASSERT(usual.err == PROVEN_OK, "temp base dir ok", NULL);
    proven_result_u8str_t tdir = proven_fs_temp_dir_create(g_heap, proven_u8str_as_view(&usual.value), sv("test_fs_attrs_"));
    proven_u8str_destroy(g_heap, &usual.value);
    PROVEN_TEST_ASSERT(tdir.err == PROVEN_OK, "temp dir created", NULL);
    proven_u8str_view_t rv = proven_u8str_as_view(&tdir.value);
    PROVEN_TEST_ASSERT(rv.size < sizeof g_root, "temp dir fits", NULL);
    memcpy(g_root, rv.ptr, rv.size);
    g_root[rv.size] = '\0';

    char pbuf[1024];
    proven_result_dirh_t dr = proven_fs_dirh_open(g_heap, sv(g_root));
    PROVEN_TEST_ASSERT(dr.err == PROVEN_OK, "dirh_open ok", NULL);
    proven_fs_dirh_t dir = dr.value;

    PROVEN_TEST_SECTION("fchmod, chmod_at, and stat.attrs", "Verify handle permission updates and READONLY reflection.", NULL);
    proven_result_file_t fr = proven_fs_open_at(dir, sv("data.bin"),
                                                PROVEN_FS_READ | PROVEN_FS_WRITE | PROVEN_FS_CREATE | PROVEN_FS_TRUNC);
    PROVEN_TEST_ASSERT(fr.err == PROVEN_OK, "open_at data.bin ok", NULL);
    PROVEN_TEST_ASSERT(proven_fs_write_all(fr.value, proven_mem_view_from_u8(sv("hello"))) == PROVEN_OK, "write hello", NULL);

    PROVEN_TEST_ASSERT(proven_fs_fchmod(fr.value, 0600u) == PROVEN_OK, "fchmod 0600", NULL);
    PROVEN_TEST_ASSERT(proven_fs_fchmod(fr.value, (proven_fs_perms_t)010000u) == PROVEN_ERR_INVALID_ARG,
                       "fchmod rejects extra bits", NULL);

    proven_fs_stat_t st = {0};
    PROVEN_TEST_ASSERT(proven_fs_fstat(fr.value, &st) == PROVEN_OK, "fstat ok", NULL);
    PROVEN_TEST_ASSERT((st.attrs_supported & PROVEN_FS_ATTR_READONLY) != 0u, "READONLY supported", NULL);
    PROVEN_TEST_ASSERT((st.attrs & PROVEN_FS_ATTR_READONLY) == 0u, "writable not READONLY", NULL);
#if !defined(_WIN32) && !defined(_WIN64)
    PROVEN_TEST_ASSERT(st.perms == 0600u, "fstat perms 0600", NULL);
#endif

    PROVEN_TEST_SECTION("set_attrs and set_attrs_at", "Verify attribute masking and invalid-mask refusal.", NULL);
    PROVEN_TEST_ASSERT(proven_fs_set_attrs(fr.value, PROVEN_FS_ATTR_READONLY, PROVEN_FS_ATTR_READONLY) == PROVEN_OK,
                       "set_attrs READONLY on", NULL);
    PROVEN_TEST_ASSERT(proven_fs_fstat(fr.value, &st) == PROVEN_OK, "fstat after readonly", NULL);
    PROVEN_TEST_ASSERT((st.attrs & PROVEN_FS_ATTR_READONLY) != 0u, "READONLY observed", NULL);

    PROVEN_TEST_ASSERT(proven_fs_set_attrs(fr.value, (proven_u32)(1u << 28), 0u) == PROVEN_ERR_INVALID_ARG,
                       "set_attrs unknown mask rejected", NULL);
    PROVEN_TEST_ASSERT(proven_fs_close(fr.value) == PROVEN_OK, "close data.bin", NULL);

    PROVEN_TEST_ASSERT(proven_fs_chmod_at(dir, sv("data.bin"), 0600u) == PROVEN_OK, "chmod_at clears readonly", NULL);
    PROVEN_TEST_ASSERT(proven_fs_stat_at(dir, sv("data.bin"), &st) == PROVEN_OK, "stat_at data.bin ok", NULL);
    PROVEN_TEST_ASSERT((st.attrs & PROVEN_FS_ATTR_READONLY) == 0u, "READONLY cleared", NULL);

    PROVEN_TEST_ASSERT(proven_fs_set_attrs_at(dir, sv("data.bin"), PROVEN_FS_ATTR_READONLY, PROVEN_FS_ATTR_READONLY) == PROVEN_OK,
                       "set_attrs_at READONLY on", NULL);
    PROVEN_TEST_ASSERT(proven_fs_set_attrs_at(dir, sv("data.bin"), PROVEN_FS_ATTR_READONLY, 0u) == PROVEN_OK,
                       "set_attrs_at READONLY off", NULL);

    PROVEN_TEST_SECTION("statfs_dirh, statfs_file, and statfs", "Verify volume space metrics across dirh, file, and path.", NULL);
    proven_fs_statfs_t sfs_d = {0}, sfs_f = {0}, sfs_p = {0};
    PROVEN_TEST_ASSERT(proven_fs_statfs_dirh(dir, &sfs_d) == PROVEN_OK, "statfs_dirh ok", NULL);
    PROVEN_TEST_ASSERT(sfs_d.block_size > 0u && sfs_d.max_name_bytes > 0u && sfs_d.total_bytes >= sfs_d.avail_bytes,
                       "statfs_dirh bounds sane", NULL);

    fr = proven_fs_open_at(dir, sv("data.bin"), PROVEN_FS_READ);
    PROVEN_TEST_ASSERT(fr.err == PROVEN_OK, "reopen read ok", NULL);
    PROVEN_TEST_ASSERT(proven_fs_statfs_file(fr.value, &sfs_f) == PROVEN_OK, "statfs_file ok", NULL);
    (void)proven_fs_close(fr.value);
    PROVEN_TEST_ASSERT(proven_fs_statfs(g_heap, sv(g_root), &sfs_p) == PROVEN_OK, "statfs path ok", NULL);
    PROVEN_TEST_ASSERT(sfs_d.block_size == sfs_f.block_size && sfs_d.max_name_bytes == sfs_p.max_name_bytes &&
                       sfs_d.flags == sfs_p.flags, "statfs handle and path agree", NULL);

    PROVEN_TEST_SECTION("make_owner_only_at and is_owner_only_at", "Verify owner-only narrowing and inspection under a dirh.", NULL);
    PROVEN_TEST_ASSERT(proven_fs_chmod_at(dir, sv("data.bin"), 0644u) == PROVEN_OK, "widen data.bin", NULL);
    bool oo = false;
    PROVEN_TEST_ASSERT(proven_fs_make_owner_only_at(dir, sv("data.bin")) == PROVEN_OK, "make_owner_only_at ok", NULL);
    PROVEN_TEST_ASSERT(proven_fs_is_owner_only_at(dir, sv("data.bin"), &oo) == PROVEN_OK && oo,
                       "is_owner_only_at true after narrow", NULL);
    PROVEN_TEST_ASSERT(proven_fs_is_owner_only_at(dir, sv("missing"), &oo) == PROVEN_ERR_NOT_FOUND && !oo,
                       "is_owner_only_at missing", NULL);

    PROVEN_TEST_SECTION("readlink_at, readlink, and symlink refusals", "Verify symlink target inspection and non-following refusals.", NULL);
    proven_result_u8str_t rlink = proven_fs_readlink_at(g_heap, dir, sv("data.bin"));
    PROVEN_TEST_ASSERT(rlink.err == PROVEN_ERR_INVALID_STATE, "readlink_at on regular file is INVALID_STATE", NULL);
    rlink = proven_fs_readlink(g_heap, at(pbuf, "missing_link"));
    PROVEN_TEST_ASSERT(rlink.err == PROVEN_ERR_NOT_FOUND, "readlink missing is NOT_FOUND", NULL);

    proven_err_t sl_err = proven_fs_symlink(g_heap, sv("data.bin"), at(pbuf, "slink"));
    if (sl_err == PROVEN_OK) {
        rlink = proven_fs_readlink_at(g_heap, dir, sv("slink"));
        PROVEN_TEST_ASSERT(rlink.err == PROVEN_OK, "readlink_at slink ok", NULL);
        PROVEN_TEST_ASSERT(proven_u8str_view_eq(proven_u8str_as_view(&rlink.value), sv("data.bin")),
                           "readlink_at matches target", NULL);
        proven_u8str_destroy(g_heap, &rlink.value);

        rlink = proven_fs_readlink(g_heap, at(pbuf, "slink"));
        PROVEN_TEST_ASSERT(rlink.err == PROVEN_OK &&
                           proven_u8str_view_eq(proven_u8str_as_view(&rlink.value), sv("data.bin")),
                           "readlink path matches target", NULL);
        proven_u8str_destroy(g_heap, &rlink.value);

        PROVEN_TEST_ASSERT(proven_fs_chmod_at(dir, sv("slink"), 0600u) == PROVEN_ERR_IS_LINK,
                           "chmod_at refuses symlink", NULL);
        PROVEN_TEST_ASSERT(proven_fs_set_attrs_at(dir, sv("slink"), PROVEN_FS_ATTR_READONLY, 0u) == PROVEN_ERR_IS_LINK,
                           "set_attrs_at refuses symlink", NULL);
        PROVEN_TEST_ASSERT(proven_fs_make_owner_only_at(dir, sv("slink")) == PROVEN_ERR_IS_LINK,
                           "make_owner_only_at refuses symlink", NULL);
        PROVEN_TEST_ASSERT(proven_fs_is_owner_only_at(dir, sv("slink"), &oo) == PROVEN_ERR_IS_LINK && !oo,
                           "is_owner_only_at refuses symlink", NULL);
        (void)proven_fs_remove(g_heap, at(pbuf, "slink"));
    } else {
        PROVEN_TEST_INFO("symlink creation denied on host; symlink refusal sub-checks skipped");
    }

    (void)proven_fs_chmod_at(dir, sv("data.bin"), 0600u);
    (void)proven_fs_remove_at(dir, sv("data.bin"), PROVEN_FS_TYPE_FILE);
    proven_fs_dirh_close(dir);
    (void)proven_fs_rmdir(g_heap, sv(g_root));
    proven_u8str_destroy(g_heap, &tdir.value);

    PROVEN_TEST_PASS("fs attrs ok");
    return 0;
}
