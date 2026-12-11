/* SPDX-License-Identifier: MIT */
#include "proven.h"
#include "proven_test.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#if defined(_WIN32) || defined(_WIN64)
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <aclapi.h>
#else
#include <sys/stat.h>
#endif

/* RFC-0070 P2: files and directories only their owner may use - made so, checked, narrowed. */

static proven_allocator_t g_heap;
static char g_root[512];

static proven_u8str_view_t sv(const char *s) { return (proven_u8str_view_t){ .ptr = (const proven_byte_t *)s, .size = strlen(s) }; }
static proven_u8str_view_t at(char *buf, const char *name) {
    snprintf(buf, 1024, "%s/%s", g_root, name);
    return sv(buf);
}

static bool owner_only(proven_u8str_view_t path) {
    bool b = true;
    PROVEN_TEST_ASSERT(proven_fs_path_is_owner_only(g_heap, path, &b) == PROVEN_OK, "the check answers", (const char *)path.ptr);
    return b;
}

static void make_plain(proven_u8str_view_t path) {
    PROVEN_TEST_ASSERT(proven_fs_write_file(g_heap, path, proven_mem_view_from_u8(sv("plain"))) == PROVEN_OK, "a plain file", (const char *)path.ptr);
}

/* Give others access the way a careless tool would: POSIX a group read bit, Windows Everyone (by SID,
 * which no language renames) allowed to read. False when this machine would not do it. */
static bool widen(const char *path) {
#if defined(_WIN32) || defined(_WIN64)
    char cmd[1200];
    snprintf(cmd, sizeof cmd, "icacls \"%s\" /grant *S-1-1-0:R >nul 2>nul", path);
    return system(cmd) == 0;
#else
    return proven_fs_chmod(g_heap, sv(path), PROVEN_FS_PERM_OWNER_R | PROVEN_FS_PERM_OWNER_W | PROVEN_FS_PERM_GROUP_R) == PROVEN_OK;
#endif
}

#if defined(_WIN32) || defined(_WIN64)
/* The DACL read back: protected, exactly two allow entries, for the user and SYSTEM; the user owns it. */
static bool exactly_user_and_system(proven_u8str_view_t path) {
    HANDLE h = CreateFileA((const char *)path.ptr, READ_CONTROL, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
                           OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL);
    if (h == INVALID_HANDLE_VALUE) return false;
    PSID owner = NULL;
    PACL dacl = NULL;
    PSECURITY_DESCRIPTOR sd = NULL;
    DWORD e = GetSecurityInfo(h, SE_FILE_OBJECT, OWNER_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION, &owner, NULL, &dacl, NULL, &sd);
    CloseHandle(h);
    if (e != ERROR_SUCCESS) return false;
    union { TOKEN_USER tu; BYTE raw[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE]; } user;
    BYTE system_sid[SECURITY_MAX_SID_SIZE];
    DWORD n = 0, sz = sizeof system_sid;
    HANDLE tok = NULL;
    bool ok = OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &tok) &&
              GetTokenInformation(tok, TokenUser, user.raw, sizeof user.raw, &n) &&
              CreateWellKnownSid(WinLocalSystemSid, NULL, system_sid, &sz);
    if (tok) CloseHandle(tok);
    SECURITY_DESCRIPTOR_CONTROL control = 0;
    DWORD revision = 0;
    ok = ok && GetSecurityDescriptorControl(sd, &control, &revision) && (control & SE_DACL_PROTECTED) &&
         owner && EqualSid(owner, user.tu.User.Sid) && dacl && dacl->AceCount == 2;
    for (DWORD i = 0; ok && i < dacl->AceCount; ++i) {
        void *ace = NULL;
        ok = GetAce(dacl, i, &ace) && ((ACE_HEADER *)ace)->AceType == ACCESS_ALLOWED_ACE_TYPE;
        if (ok) {
            PSID sid = (PSID)&((ACCESS_ALLOWED_ACE *)ace)->SidStart;
            ok = EqualSid(sid, user.tu.User.Sid) || EqualSid(sid, (PSID)system_sid);
        }
    }
    LocalFree(sd);
    return ok;
}
#else
static unsigned mode_of(proven_u8str_view_t path) {
    struct stat st;
    return stat((const char *)path.ptr, &st) == 0 ? (unsigned)(st.st_mode & 0777) : 0xFFFFu;
}
#endif

int main(void) {
    g_heap = proven_heap_allocator();
    PROVEN_TEST_SUITE("owner-only files", "RFC-0070 P2.",
                      "Inspect the owner-only section at the end of src/proven/fs.c and proven_sys_fs_*owner_only* in platform/proven_sys_fs.c.");
    char p[1024], q[1024];

    proven_result_u8str_t usual = proven_fs_temp_dir(g_heap);
    PROVEN_TEST_ASSERT(usual.err == PROVEN_OK, "the usual place", "");
    proven_result_u8str_t made = proven_fs_temp_dir_create(g_heap, proven_u8str_as_view(&usual.value), sv("proven-owner-"));
    PROVEN_TEST_ASSERT(made.err == PROVEN_OK, "a directory of our own", "");
    snprintf(g_root, sizeof g_root, "%.*s", (int)proven_u8str_as_view(&made.value).size, (const char *)proven_u8str_as_view(&made.value).ptr);
    proven_result_dirh_t root = proven_fs_dirh_open(g_heap, sv(g_root));
    PROVEN_TEST_ASSERT(root.err == PROVEN_OK, "the directory opens as a handle", "");
    const proven_fs_dirh_t d = root.value;

    PROVEN_TEST_SECTION("the mode word", "PROVEN_FS_OWNER_ONLY describes a creation: without CREATE or CREATE_NEW it is refused.", "");
    {
        PROVEN_TEST_ASSERT(proven_fs_open(g_heap, at(p, "x"), PROVEN_FS_WRITE | PROVEN_FS_OWNER_ONLY).err == PROVEN_ERR_INVALID_ARG, "open: alone", "");
        PROVEN_TEST_ASSERT(proven_fs_open_at(d, sv("x"), PROVEN_FS_READ | PROVEN_FS_OWNER_ONLY).err == PROVEN_ERR_INVALID_ARG, "open_at: alone", "");
        bool b = true;
        PROVEN_TEST_ASSERT(proven_fs_path_is_owner_only(g_heap, at(p, "none"), &b) == PROVEN_ERR_NOT_FOUND && !b, "nothing there", "");
        PROVEN_TEST_ASSERT(proven_fs_path_is_owner_only(g_heap, at(p, "none"), NULL) == PROVEN_ERR_INVALID_ARG, "no out", "");
    }

    PROVEN_TEST_SECTION("made owner-only", "Each creating call: a file by path and under a handle, a directory by path and under a handle.",
                        "POSIX: no group or other bit; Windows: owned by the user, a protected DACL of the user and SYSTEM only.");
    {
        proven_result_file_t f = proven_fs_open(g_heap, at(p, "key"), PROVEN_FS_WRITE | PROVEN_FS_CREATE_NEW | PROVEN_FS_OWNER_ONLY);
        PROVEN_TEST_ASSERT(f.err == PROVEN_OK, "created by path", "");
        bool b = false;
        PROVEN_TEST_ASSERT(proven_fs_is_owner_only(f.value, &b) == PROVEN_OK && b, "the open file is owner-only", "");
        PROVEN_TEST_ASSERT(proven_fs_write_all(f.value, proven_mem_view_from_u8(sv("secret"))) == PROVEN_OK && proven_fs_close(f.value) == PROVEN_OK, "written", "");
        PROVEN_TEST_ASSERT(owner_only(sv(p)), "and by its path", "");

        f = proven_fs_open_at(d, sv("pin"), PROVEN_FS_WRITE | PROVEN_FS_CREATE | PROVEN_FS_OWNER_ONLY);
        PROVEN_TEST_ASSERT(f.err == PROVEN_OK, "created under the handle", "");
        PROVEN_TEST_ASSERT(proven_fs_is_owner_only(f.value, &b) == PROVEN_OK && b && proven_fs_close(f.value) == PROVEN_OK, "owner-only", "");
        PROVEN_TEST_ASSERT(proven_fs_mkdir_owner_only(g_heap, at(p, "keys")) == PROVEN_OK && owner_only(sv(p)), "a directory by path", "");
        PROVEN_TEST_ASSERT(proven_fs_mkdir_owner_only_at(d, sv("keys2")) == PROVEN_OK && owner_only(at(q, "keys2")), "a directory under the handle", "");
        PROVEN_TEST_ASSERT(proven_fs_mkdir_owner_only_at(d, sv("keys2")) == PROVEN_ERR_EXISTS, "a taken name", "");
        PROVEN_TEST_ASSERT(proven_fs_mkdir_owner_only(g_heap, at(p, "keys")) == PROVEN_ERR_EXISTS, "a taken path", "");
#if defined(_WIN32) || defined(_WIN64)
        PROVEN_TEST_ASSERT(exactly_user_and_system(at(p, "key")) && exactly_user_and_system(at(q, "pin")) &&
                           exactly_user_and_system(at(p, "keys")) && exactly_user_and_system(at(q, "keys2")), "the DACLs read back", "");
#else
        PROVEN_TEST_ASSERT((mode_of(at(p, "key")) & 077) == 0 && (mode_of(at(q, "pin")) & 077) == 0, "files: no group or other bit", "");
        PROVEN_TEST_ASSERT((mode_of(at(p, "keys")) & 077) == 0 && (mode_of(at(q, "keys2")) & 077) == 0, "directories: none either", "");
#endif
        /* An append-only handle (Windows: no right to read the security on it) still answers. */
        f = proven_fs_open(g_heap, at(p, "key"), PROVEN_FS_APPEND);
        PROVEN_TEST_ASSERT(f.err == PROVEN_OK && proven_fs_is_owner_only(f.value, &b) == PROVEN_OK && b && proven_fs_close(f.value) == PROVEN_OK, "append-only by path", "");
        f = proven_fs_open_at(d, sv("pin"), PROVEN_FS_APPEND);
        PROVEN_TEST_ASSERT(f.err == PROVEN_OK && proven_fs_is_owner_only(f.value, &b) == PROVEN_OK && b && proven_fs_close(f.value) == PROVEN_OK, "append-only under the handle", "");
    }

    PROVEN_TEST_SECTION("an existing file is opened as it is", "The flag describes a creation; a file already there keeps its permissions.", "");
    {
        make_plain(at(p, "old"));
        if (widen(p)) {
            PROVEN_TEST_ASSERT(!owner_only(sv(p)), "widened: not owner-only", "");
            proven_result_file_t f = proven_fs_open(g_heap, sv(p), PROVEN_FS_WRITE | PROVEN_FS_CREATE | PROVEN_FS_OWNER_ONLY);
            PROVEN_TEST_ASSERT(f.err == PROVEN_OK && proven_fs_close(f.value) == PROVEN_OK, "opened", "");
            PROVEN_TEST_ASSERT(!owner_only(sv(p)), "and still not owner-only", "");
            f = proven_fs_open_at(d, sv("old"), PROVEN_FS_WRITE | PROVEN_FS_CREATE | PROVEN_FS_TRUNC | PROVEN_FS_OWNER_ONLY);
            PROVEN_TEST_ASSERT(f.err == PROVEN_OK && proven_fs_close(f.value) == PROVEN_OK && !owner_only(sv(p)), "under the handle, truncated, the same", "");
        } else {
            fprintf(stderr, "[PROVEN][TEST][NOTE] widening refused here: the existing-file checks did not run\n");
        }
    }

    PROVEN_TEST_SECTION("narrowed", "proven_fs_make_owner_only on a widened file, and on a directory: only that object changes.", "");
    {
        make_plain(at(p, "wide"));
        if (widen(p)) {
            PROVEN_TEST_ASSERT(!owner_only(sv(p)), "widened", "");
            PROVEN_TEST_ASSERT(proven_fs_make_owner_only(g_heap, sv(p)) == PROVEN_OK && owner_only(sv(p)), "narrowed", "");
#if defined(_WIN32) || defined(_WIN64)
            PROVEN_TEST_ASSERT(exactly_user_and_system(sv(p)), "the DACL read back", "");
#else
            PROVEN_TEST_ASSERT(mode_of(sv(p)) == 0600, "the owner's bits kept, the group's cleared", "");
#endif
            /* A directory: its own permissions narrow, what it holds keeps its own. */
            PROVEN_TEST_ASSERT(proven_fs_mkdir(g_heap, at(p, "box")) == PROVEN_OK, "a plain directory", "");
            make_plain(at(q, "box/inside"));
            PROVEN_TEST_ASSERT(widen(q) && !owner_only(sv(q)), "a widened file inside", "");
#if !defined(_WIN32) && !defined(_WIN64)
            PROVEN_TEST_ASSERT(proven_fs_chmod(g_heap, sv(p), (proven_fs_perms_t)0755) == PROVEN_OK && !owner_only(sv(p)), "the directory open to all", "");
#endif
            PROVEN_TEST_ASSERT(proven_fs_make_owner_only(g_heap, sv(p)) == PROVEN_OK && owner_only(sv(p)), "the directory narrowed", "");
            PROVEN_TEST_ASSERT(!owner_only(sv(q)), "what it held keeps its permissions", "");
            PROVEN_TEST_ASSERT(proven_fs_make_owner_only(g_heap, sv(q)) == PROVEN_OK && owner_only(sv(q)), "until narrowed itself", "");
        } else {
            fprintf(stderr, "[PROVEN][TEST][NOTE] widening refused here: the narrowing checks did not run\n");
        }
        PROVEN_TEST_ASSERT(proven_fs_make_owner_only(g_heap, at(p, "none")) == PROVEN_ERR_NOT_FOUND, "nothing there", "");
    }

#if defined(_WIN32) || defined(_WIN64)
    PROVEN_TEST_SECTION("made inside an owner-only directory", "Windows: a file made there by a plain create inherits the user and SYSTEM only.",
                        "Its owner is the process's default owner (Administrators in an elevated session), so only the DACL is checked.");
    {
        make_plain(at(p, "keys/plain"));
        HANDLE h = CreateFileA(p, READ_CONTROL, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0, NULL);
        PROVEN_TEST_ASSERT(h != INVALID_HANDLE_VALUE, "opened for its security", "");
        PACL dacl = NULL;
        PSECURITY_DESCRIPTOR sd = NULL;
        PROVEN_TEST_ASSERT(GetSecurityInfo(h, SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, NULL, NULL, &dacl, NULL, &sd) == ERROR_SUCCESS && dacl && dacl->AceCount == 2,
                           "two inherited entries", "");
        LocalFree(sd);
        CloseHandle(h);
    }
#else
    PROVEN_TEST_SECTION("a link at the name", "Under a handle a link is never followed, owner-only or not.", "");
    {
        snprintf(q, sizeof q, "%s/key", g_root);
        PROVEN_TEST_ASSERT(proven_fs_symlink(g_heap, sv(q), at(p, "ln")) == PROVEN_OK, "a link", "");
        PROVEN_TEST_ASSERT(proven_fs_mkdir_owner_only_at(d, sv("ln")) == PROVEN_ERR_IS_LINK, "mkdir over it", "");
        PROVEN_TEST_ASSERT(proven_fs_open_at(d, sv("ln"), PROVEN_FS_WRITE | PROVEN_FS_CREATE | PROVEN_FS_OWNER_ONLY).err == PROVEN_ERR_IS_LINK, "create over it", "");
        PROVEN_TEST_ASSERT(owner_only(sv(p)), "the path form follows it, to an owner-only file", "");
    }
#endif

    proven_fs_dirh_close(d);
    static const char *const files[] = { "key", "pin", "keys/plain", "old", "wide", "box/inside", "ln" };
    static const char *const dirs[] = { "keys", "keys2", "box" };
    for (size_t i = 0; i < sizeof files / sizeof files[0]; ++i) (void)proven_fs_remove(g_heap, at(p, files[i]));
    for (size_t i = 0; i < sizeof dirs / sizeof dirs[0]; ++i) (void)proven_fs_rmdir(g_heap, at(p, dirs[i]));
    PROVEN_TEST_ASSERT(proven_fs_rmdir(g_heap, proven_u8str_as_view(&made.value)) == PROVEN_OK, "nothing left", "");
    proven_u8str_destroy(g_heap, &made.value);
    proven_u8str_destroy(g_heap, &usual.value);
    PROVEN_TEST_PASS("owner-only from the first instant, checked, and narrowed one object at a time.");
    return 0;
}
