/* SPDX-License-Identifier: MIT */
#if !defined(_WIN32) && !defined(_WIN64)
#if defined(__linux__) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE                    /* O_TMPFILE */
#endif
#ifndef _DEFAULT_SOURCE
#define _DEFAULT_SOURCE
#endif
#if defined(__APPLE__) && !defined(_DARWIN_C_SOURCE)
#define _DARWIN_C_SOURCE               /* st_mtimespec */
#endif
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#endif

#include "proven_sys_fs.h"
#include <sys/stat.h>

#if defined(_WIN32) || defined(_WIN64)
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <winternl.h>                  /* UNICODE_STRING, OBJECT_ATTRIBUTES: the calls under a handle */
#include <aclapi.h>                    /* GetSecurityInfo: owner-only files */
#if defined(_MSC_VER)
#pragma comment(lib, "advapi32.lib")   /* mingw-w64 links it by default */
#endif
#include <string.h>
#include <direct.h>
#include <io.h>
#else
#include <unistd.h>
#include <dirent.h>
#include <fcntl.h>
#include <sys/file.h>
#include <sys/mman.h>
#include <time.h>
#include <stdlib.h>
#include <stdio.h>
#include <errno.h>
#include <string.h>
#include <limits.h>
#if defined(__linux__)
#include <sys/syscall.h>
#endif
#endif

#if !defined(_WIN32) && !defined(_WIN64)
/* A directory iterator: the stream, and its directory's device, which every entry it lists shares
 * (read once at the open, not once per entry). */
typedef struct { DIR *d; unsigned long long dev; } posix_dir_t;

static proven_sys_dir_handle_t posix_dir_wrap(DIR *d) {
    if (!d) return (proven_sys_dir_handle_t){ .internal = NULL };
    posix_dir_t *pd = malloc(sizeof *pd);
    if (!pd) { closedir(d); return (proven_sys_dir_handle_t){ .internal = NULL }; }
    struct stat st;
    pd->d = d;
    pd->dev = (dirfd(d) >= 0 && fstat(dirfd(d), &st) == 0) ? (unsigned long long)st.st_dev : 0;
    return (proven_sys_dir_handle_t){ .internal = pd };
}
#define POSIX_DIR(h) (((posix_dir_t *)(h).internal)->d)
#endif

// Internal helper for UTF-8 to Wide conversion on Windows
#if defined(_WIN32) || defined(_WIN64)
/*
 * UTF-8 to UTF-16 and nothing else: no GetFullPathNameW. For text that is not a path to open
 * now - a symlink's TARGET, which the link resolves later from its own directory. Passing it
 * through utf8_to_wide_alloc made every relative target absolute against the CURRENT directory,
 * so "sub/rel -> t" pointed at ./t instead of sub/t (B-033, measured on Windows 11).
 */
static wchar_t *utf8_to_wide_plain(const char *src) {
    if (!src) return NULL;
    int len = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, src, -1, NULL, 0);
    if (len <= 0) return NULL;
    wchar_t *dst = HeapAlloc(GetProcessHeap(), 0, (size_t)len * sizeof(wchar_t));
    if (!dst) return NULL;
    if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, src, -1, dst, len) <= 0) {
        HeapFree(GetProcessHeap(), 0, dst);
        return NULL;
    }
    return dst;
}

static wchar_t *utf8_to_wide_alloc(const char *src) {
    if (!src) return NULL;
    int len = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, src, -1, NULL, 0);
    if (len <= 0) return NULL;
    
    // Allocate temporary buffer for initial conversion
    size_t len_sz = (size_t)len;
    wchar_t *tmp = HeapAlloc(GetProcessHeap(), 0, len_sz * sizeof(wchar_t));
    if (!tmp) return NULL;
    
    if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, src, -1, tmp, len) <= 0) {
        HeapFree(GetProcessHeap(), 0, tmp);
        return NULL;
    }

    // Get full path length
    DWORD full_len = GetFullPathNameW(tmp, 0, NULL, NULL);
    if (full_len == 0) {
        HeapFree(GetProcessHeap(), 0, tmp);
        return NULL;
    }

    // Allocate enough including potential \\?\ prefix
    wchar_t *dst = HeapAlloc(GetProcessHeap(), 0, (full_len + 8) * sizeof(wchar_t));
    if (!dst) {
        HeapFree(GetProcessHeap(), 0, tmp);
        return NULL;
    }

    GetFullPathNameW(tmp, full_len, dst, NULL);
    HeapFree(GetProcessHeap(), 0, tmp);

    // If it's a long absolute path and not already prefixed
    if (full_len >= MAX_PATH && wcsncmp(dst, L"\\\\?\\", 4) != 0 && wcsncmp(dst, L"\\\\.\\", 4) != 0) {
        wchar_t *prefixed = HeapAlloc(GetProcessHeap(), 0, (full_len + 8) * sizeof(wchar_t));
        if (prefixed) {
            if (wcsncmp(dst, L"\\\\", 2) == 0) { // UNC path
                lstrcpyW(prefixed, L"\\\\?\\UNC\\");
                lstrcatW(prefixed, dst + 2);
            } else {
                lstrcpyW(prefixed, L"\\\\?\\");
                lstrcatW(prefixed, dst);
            }
            HeapFree(GetProcessHeap(), 0, dst);
            return prefixed;
        }
    }

    return dst;
}
#endif

/* Why an open failed, from the system's number. */
#if defined(_WIN32) || defined(_WIN64)
static proven_sys_fs_open_result_t open_reason(DWORD e) {
    if (e == ERROR_FILE_NOT_FOUND || e == ERROR_PATH_NOT_FOUND) return PROVEN_SYS_FS_OPEN_NOT_FOUND;
    if (e == ERROR_ACCESS_DENIED) return PROVEN_SYS_FS_OPEN_DENIED;
    if (e == ERROR_SHARING_VIOLATION || e == ERROR_LOCK_VIOLATION) return PROVEN_SYS_FS_OPEN_BUSY;
    if (e == ERROR_FILE_EXISTS || e == ERROR_ALREADY_EXISTS) return PROVEN_SYS_FS_OPEN_EXISTS;
    return PROVEN_SYS_FS_OPEN_ERROR;
}
#else
static proven_sys_fs_open_result_t open_reason(int e) {
    if (e == ENOENT || e == ENOTDIR) return PROVEN_SYS_FS_OPEN_NOT_FOUND;
    if (e == EACCES || e == EPERM || e == EROFS) return PROVEN_SYS_FS_OPEN_DENIED;
    if (e == EBUSY || e == ETXTBSY) return PROVEN_SYS_FS_OPEN_BUSY;
    if (e == EEXIST) return PROVEN_SYS_FS_OPEN_EXISTS;
    return PROVEN_SYS_FS_OPEN_ERROR;
}
#endif

#if defined(_WIN32) || defined(_WIN64)
/* Owner-only (RFC-0070 P2): the process's user, SYSTEM, and a descriptor naming the user as owner
 * with a protected DACL that allows those two full control - inherited by files and directories
 * made inside, for a directory. Measured on Windows 11 (2026-12-11): an elevated session's default
 * owner is Administrators, so the owner is named here; CreateFileW, CreateDirectoryW and NtCreateFile
 * apply the descriptor only when they create, and leave an existing file's alone. */
typedef struct {
    SECURITY_DESCRIPTOR sd;
    union { TOKEN_USER tu; BYTE raw[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE]; } user;
    BYTE system[SECURITY_MAX_SID_SIZE];
    union { ACL acl; BYTE raw[sizeof(ACL) + 2 * (sizeof(ACCESS_ALLOWED_ACE) + SECURITY_MAX_SID_SIZE)]; } dacl;
} pv_owner_only_t;

static bool pv_sids(pv_owner_only_t *o) {
    HANDLE tok = NULL;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &tok)) return false;
    DWORD n = 0;
    const bool got = GetTokenInformation(tok, TokenUser, o->user.raw, (DWORD)sizeof o->user.raw, &n) != 0;
    CloseHandle(tok);
    DWORD sz = (DWORD)sizeof o->system;
    return got && CreateWellKnownSid(WinLocalSystemSid, NULL, o->system, &sz) != 0;
}

static SECURITY_DESCRIPTOR *pv_owner_only_sd(pv_owner_only_t *o, bool dir) {
    if (!pv_sids(o)) return NULL;
    const DWORD inherit = dir ? (OBJECT_INHERIT_ACE | CONTAINER_INHERIT_ACE) : 0;
    if (!InitializeAcl(&o->dacl.acl, (DWORD)sizeof o->dacl.raw, ACL_REVISION) ||
        !AddAccessAllowedAceEx(&o->dacl.acl, ACL_REVISION, inherit, FILE_ALL_ACCESS, o->user.tu.User.Sid) ||
        !AddAccessAllowedAceEx(&o->dacl.acl, ACL_REVISION, inherit, FILE_ALL_ACCESS, (PSID)o->system) ||
        !InitializeSecurityDescriptor(&o->sd, SECURITY_DESCRIPTOR_REVISION) ||
        !SetSecurityDescriptorOwner(&o->sd, o->user.tu.User.Sid, FALSE) ||
        !SetSecurityDescriptorDacl(&o->sd, TRUE, &o->dacl.acl, FALSE) ||
        !SetSecurityDescriptorControl(&o->sd, SE_DACL_PROTECTED, SE_DACL_PROTECTED)) return NULL;
    return &o->sd;
}

/* The check, on an owner and a DACL read from the object. Fails closed: no DACL (everyone), an owner
 * other than the user, an allow entry giving another SID any access, or an entry of a type not known. */
static bool pv_judge(PSID owner, PACL dacl) {
    pv_owner_only_t o;
    if (!pv_sids(&o) || !owner || !dacl || !EqualSid(owner, o.user.tu.User.Sid)) return false;
    for (DWORD i = 0; i < dacl->AceCount; ++i) {
        void *ace = NULL;
        if (!GetAce(dacl, i, &ace)) return false;
        const ACE_HEADER *h = (const ACE_HEADER *)ace;
        if (h->AceFlags & INHERIT_ONLY_ACE) continue;                 /* for what is made inside, not this */
        switch (h->AceType) {
            case ACCESS_DENIED_ACE_TYPE: case ACCESS_DENIED_OBJECT_ACE_TYPE:
            case ACCESS_DENIED_CALLBACK_ACE_TYPE: case ACCESS_DENIED_CALLBACK_OBJECT_ACE_TYPE:
                continue;                                             /* takes away, never gives */
            case ACCESS_ALLOWED_ACE_TYPE: {
                const ACCESS_ALLOWED_ACE *a = (const ACCESS_ALLOWED_ACE *)ace;
                PSID sid = (PSID)&a->SidStart;
                if (a->Mask != 0 && !EqualSid(sid, o.user.tu.User.Sid) && !EqualSid(sid, (PSID)o.system)) return false;
                continue;
            }
            default:
                return false;
        }
    }
    return true;
}

static proven_sys_fs_open_result_t pv_judge_handle(HANDLE h, bool *out) {
    PSID owner = NULL;
    PACL dacl = NULL;
    PSECURITY_DESCRIPTOR sd = NULL;
    DWORD e = GetSecurityInfo(h, SE_FILE_OBJECT, OWNER_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION,
                              &owner, NULL, &dacl, NULL, &sd);
    if (e == ERROR_ACCESS_DENIED) {
        /* A handle opened without READ_CONTROL (append-only, attributes-only): a second handle to the
         * same file, asking for nothing else. */
        HANDLE r = ReOpenFile(h, READ_CONTROL, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, 0);
        if (r == INVALID_HANDLE_VALUE) return open_reason(GetLastError());
        e = GetSecurityInfo(r, SE_FILE_OBJECT, OWNER_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION,
                            &owner, NULL, &dacl, NULL, &sd);
        CloseHandle(r);
    }
    if (e != ERROR_SUCCESS) return open_reason(e);
    *out = pv_judge(owner, dacl);
    LocalFree(sd);
    return PROVEN_SYS_FS_OPEN_OK;
}
#endif

proven_sys_file_handle_t proven_sys_fs_open_checked(const char *path, int flags,
                                                    proven_sys_fs_open_result_t *out_reason) {
    proven_sys_fs_open_result_t reason = PROVEN_SYS_FS_OPEN_OK;
    if (!path) {
        if (out_reason) *out_reason = PROVEN_SYS_FS_OPEN_ERROR;
#if defined(_WIN32) || defined(_WIN64)
        return (proven_sys_file_handle_t){ .handle = NULL };
#else
        return (proven_sys_file_handle_t){ .fd = -1 };
#endif
    }
#if defined(_WIN32) || defined(_WIN64)
    wchar_t *wpath = utf8_to_wide_alloc(path);
    if (!wpath) return (proven_sys_file_handle_t){ .handle = NULL };

    DWORD access = 0;
    if (flags & PROVEN_SYS_FS_READ) access |= GENERIC_READ;
    if (flags & PROVEN_SYS_FS_APPEND) {
        access |= FILE_APPEND_DATA;
    } else if (flags & PROVEN_SYS_FS_WRITE) {
        access |= GENERIC_WRITE;
    }
    if ((flags & PROVEN_SYS_FS_TRUNC) && !(flags & PROVEN_SYS_FS_APPEND)) access |= GENERIC_WRITE;

    DWORD disposition = OPEN_EXISTING;
    if (flags & PROVEN_SYS_FS_CREATE_NEW) {
        disposition = CREATE_NEW;
    } else if ((flags & PROVEN_SYS_FS_CREATE) && (flags & PROVEN_SYS_FS_TRUNC)) {
        disposition = CREATE_ALWAYS;
    } else if (flags & PROVEN_SYS_FS_CREATE) {
        disposition = OPEN_ALWAYS;
    } else if (flags & PROVEN_SYS_FS_TRUNC) {
        disposition = TRUNCATE_EXISTING;
    }

    DWORD share = FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE;

    pv_owner_only_t oo;
    SECURITY_ATTRIBUTES sa = { sizeof sa, NULL, FALSE };
    if (flags & PROVEN_SYS_FS_OWNER_ONLY) {
        sa.lpSecurityDescriptor = pv_owner_only_sd(&oo, false);
        if (!sa.lpSecurityDescriptor) {
            HeapFree(GetProcessHeap(), 0, wpath);
            if (out_reason) *out_reason = PROVEN_SYS_FS_OPEN_ERROR;
            return (proven_sys_file_handle_t){ .handle = NULL };
        }
    }
    HANDLE h = CreateFileW(wpath, access, share, sa.lpSecurityDescriptor ? &sa : NULL, disposition, FILE_ATTRIBUTE_NORMAL, NULL);
    /* Read the error BEFORE the free: HeapFree can overwrite the thread's last-error value. */
    DWORD open_error = (h == INVALID_HANDLE_VALUE) ? GetLastError() : 0;
    HeapFree(GetProcessHeap(), 0, wpath);
    if (h == INVALID_HANDLE_VALUE) {
        reason = open_reason(open_error);
        if (out_reason) *out_reason = reason;
        SetLastError(open_error);
        return (proven_sys_file_handle_t){ .handle = NULL };
    }

    if (out_reason) *out_reason = PROVEN_SYS_FS_OPEN_OK;
    return (proven_sys_file_handle_t){ .handle = (void*)h };
#else
    int o_flags = 0;
    const bool wants_read = (flags & PROVEN_SYS_FS_READ) != 0;
    const bool wants_write = (flags & (PROVEN_SYS_FS_WRITE | PROVEN_SYS_FS_APPEND)) != 0;
    if (wants_read && wants_write) {
        o_flags = O_RDWR;
    } else if (wants_write) {
        o_flags = O_WRONLY;
    } else {
        o_flags = O_RDONLY;
    }

    if (flags & PROVEN_SYS_FS_APPEND) o_flags |= O_APPEND;
    if (flags & PROVEN_SYS_FS_CREATE_NEW) o_flags |= O_CREAT | O_EXCL;
    else if (flags & PROVEN_SYS_FS_CREATE) o_flags |= O_CREAT;
    
    if (flags & PROVEN_SYS_FS_TRUNC)  o_flags |= O_TRUNC;
    
    /* The mode argument only matters when this call CREATES the file. PRIVATE means the
     * file is owner-only from its first instant - not created wide and narrowed after,
     * which leaves a window a descriptor can be opened in and never closes again. */
    const int create_mode = (flags & (PROVEN_SYS_FS_PRIVATE | PROVEN_SYS_FS_OWNER_ONLY)) ? 0600 : 0666;
    int fd = open(path, o_flags, create_mode);
    if (fd < 0) {
        reason = open_reason(errno);
        if (out_reason) *out_reason = reason;
        return (proven_sys_file_handle_t){ .fd = -1 };
    }
    if (out_reason) *out_reason = PROVEN_SYS_FS_OPEN_OK;
    return (proven_sys_file_handle_t){ .fd = fd };
#endif
}

proven_sys_file_handle_t proven_sys_fs_open_nameless(const char *dir, proven_sys_fs_open_result_t *reason, bool *unknown) {
    *unknown = true;
    *reason = PROVEN_SYS_FS_OPEN_ERROR;
#if defined(_WIN32) || defined(_WIN64)
    (void)dir;
    return (proven_sys_file_handle_t){ .handle = NULL };
#else
#if defined(O_TMPFILE)
    /* O_EXCL: it can never be linked into the file system. */
    const int fd = open(dir, O_TMPFILE | O_RDWR | O_EXCL | O_CLOEXEC, 0600);
    if (fd >= 0) {
        *unknown = false;
        *reason = PROVEN_SYS_FS_OPEN_OK;
        return (proven_sys_file_handle_t){ .fd = fd };
    }
    /* EOPNOTSUPP: the file system; EISDIR, ENOENT or EINVAL: a kernel from before it. The other way, which
     * is tried then, says what else it may be. */
    if (errno != EOPNOTSUPP && errno != EISDIR && errno != EINVAL && errno != ENOENT) {
        *unknown = false;
        *reason = open_reason(errno);
    }
#else
    (void)dir;
#endif
    return (proven_sys_file_handle_t){ .fd = -1 };
#endif
}

proven_sys_file_handle_t proven_sys_fs_open_vanishing(const char *path, proven_sys_fs_open_result_t *reason) {
    *reason = PROVEN_SYS_FS_OPEN_ERROR;
#if defined(_WIN32) || defined(_WIN64)
    wchar_t *wpath = utf8_to_wide_alloc(path);
    if (!wpath) return (proven_sys_file_handle_t){ .handle = NULL };
    const HANDLE h = CreateFileW(wpath, GENERIC_READ | GENERIC_WRITE | DELETE, 0, NULL, CREATE_NEW, FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, NULL);
    const DWORD open_error = h == INVALID_HANDLE_VALUE ? GetLastError() : 0;
    HeapFree(GetProcessHeap(), 0, wpath);
    *reason = h == INVALID_HANDLE_VALUE ? open_reason(open_error) : PROVEN_SYS_FS_OPEN_OK;
    return (proven_sys_file_handle_t){ .handle = h == INVALID_HANDLE_VALUE ? NULL : (void *)h };
#else
    const int fd = open(path, O_RDWR | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
    if (fd < 0) {
        *reason = open_reason(errno);
        return (proven_sys_file_handle_t){ .fd = -1 };
    }
    if (unlink(path) != 0) {
        *reason = open_reason(errno);
        if (*reason == PROVEN_SYS_FS_OPEN_EXISTS) *reason = PROVEN_SYS_FS_OPEN_ERROR;
        (void)close(fd);
        return (proven_sys_file_handle_t){ .fd = -1 };
    }
    *reason = PROVEN_SYS_FS_OPEN_OK;
    return (proven_sys_file_handle_t){ .fd = fd };
#endif
}

proven_sys_file_handle_t proven_sys_fs_open(const char *path, int flags) {
    return proven_sys_fs_open_checked(path, flags, NULL);
}

bool proven_sys_fs_close(proven_sys_file_handle_t handle) {
#if defined(_WIN32) || defined(_WIN64)
    if (!handle.handle) return false;
    return CloseHandle((HANDLE)handle.handle) != 0;
#else
    if (handle.fd < 0) return false;
    /* EINTR on close: on Linux the descriptor is closed anyway, and retrying could close
     * a descriptor another thread has just been given. Treat it as closed. */
    if (close(handle.fd) != 0) {
        return errno == EINTR;
    }
    return true;
#endif
}

proven_sys_result_size_t proven_sys_fs_read(proven_sys_file_handle_t handle, void *buf, size_t size) {
#if defined(_WIN32) || defined(_WIN64)
    if (!handle.handle) return (proven_sys_result_size_t){ PROVEN_ERR_INVALID_ARG, 0 };
#else
    if (handle.fd < 0) return (proven_sys_result_size_t){ PROVEN_ERR_INVALID_ARG, 0 };
#endif
    if (size > 0 && !buf) return (proven_sys_result_size_t){ PROVEN_ERR_INVALID_ARG, 0 };
    if (size == 0) return (proven_sys_result_size_t){ PROVEN_OK, 0 };

#if defined(_WIN32) || defined(_WIN64)
    HANDLE h = (HANDLE)handle.handle;
    DWORD to_read = (size > 0x7FFFFFFF) ? 0x7FFFFFFF : (DWORD)size;
    DWORD read_bytes = 0;
    if (ReadFile(h, buf, to_read, &read_bytes, NULL)) {
        if (read_bytes == 0) return (proven_sys_result_size_t){ PROVEN_ERR_EOF, 0 };
        return (proven_sys_result_size_t){ PROVEN_OK, (size_t)read_bytes };
    } else {
        DWORD err = GetLastError();
        /* A pipe whose writer has closed says BROKEN_PIPE where read(2) returns 0: that is
         * the end of the stream, not a fault. */
        if (err == ERROR_HANDLE_EOF || err == ERROR_BROKEN_PIPE) return (proven_sys_result_size_t){ PROVEN_ERR_EOF, 0 };
        return (proven_sys_result_size_t){ PROVEN_ERR_IO, 0 };
    }
#else
    int fd = handle.fd;
    size_t to_read = (size > 0x7FFFFFFF) ? 0x7FFFFFFF : size;
    ssize_t r;
    do {
        r = read(fd, buf, to_read);
    } while (r < 0 && errno == EINTR);
    
    if (r < 0) return (proven_sys_result_size_t){ PROVEN_ERR_IO, 0 };
    if (r == 0) return (proven_sys_result_size_t){ PROVEN_ERR_EOF, 0 };
    return (proven_sys_result_size_t){ PROVEN_OK, (size_t)r };
#endif
}

proven_sys_result_size_t proven_sys_fs_write(proven_sys_file_handle_t handle, const void *buf, size_t size) {
#if defined(_WIN32) || defined(_WIN64)
    if (!handle.handle) return (proven_sys_result_size_t){ PROVEN_ERR_INVALID_ARG, 0 };
#else
    if (handle.fd < 0) return (proven_sys_result_size_t){ PROVEN_ERR_INVALID_ARG, 0 };
#endif
    if (size > 0 && !buf) return (proven_sys_result_size_t){ PROVEN_ERR_INVALID_ARG, 0 };
    if (size == 0) return (proven_sys_result_size_t){ PROVEN_OK, 0 };

#if defined(_WIN32) || defined(_WIN64)
    HANDLE h = (HANDLE)handle.handle;
    DWORD to_write = (size > 0x7FFFFFFF) ? 0x7FFFFFFF : (DWORD)size;
    DWORD written = 0;
    if (WriteFile(h, buf, to_write, &written, NULL)) {
        if (written == 0) return (proven_sys_result_size_t){ PROVEN_ERR_IO, 0 };
        return (proven_sys_result_size_t){ PROVEN_OK, (size_t)written };
    } else {
        return (proven_sys_result_size_t){ PROVEN_ERR_IO, 0 };
    }
#else
    int fd = handle.fd;
    size_t to_write = (size > 0x7FFFFFFF) ? 0x7FFFFFFF : size;
    ssize_t r;
    do {
        r = write(fd, buf, to_write);
    } while (r < 0 && errno == EINTR);
    
    if (r < 0) return (proven_sys_result_size_t){ PROVEN_ERR_IO, 0 };
    if (r == 0) return (proven_sys_result_size_t){ PROVEN_ERR_IO, 0 };
    return (proven_sys_result_size_t){ PROVEN_OK, (size_t)r };
#endif
}

proven_sys_result_size_t proven_sys_fs_size(proven_sys_file_handle_t handle) {
#if defined(_WIN32) || defined(_WIN64)
    if (!handle.handle) return (proven_sys_result_size_t){ PROVEN_ERR_INVALID_ARG, 0 };
    if (GetFileType((HANDLE)handle.handle) != FILE_TYPE_DISK) {
        return (proven_sys_result_size_t){ PROVEN_OK, 0 };
    }
    LARGE_INTEGER li;
    if (GetFileSizeEx((HANDLE)handle.handle, &li)) {
        uint64_t sz = (uint64_t)li.QuadPart;
        if (sz > (uint64_t)PROVEN_SIZE_MAX) return (proven_sys_result_size_t){ PROVEN_ERR_OVERFLOW, 0 };
        return (proven_sys_result_size_t){ PROVEN_OK, (size_t)sz };
    }
    return (proven_sys_result_size_t){ PROVEN_ERR_IO, 0 };
#else
    if (handle.fd < 0) return (proven_sys_result_size_t){ PROVEN_ERR_INVALID_ARG, 0 };
    struct stat st;
    if (fstat(handle.fd, &st) == 0) {
        if (!S_ISREG(st.st_mode)) return (proven_sys_result_size_t){ PROVEN_OK, 0 };
        if (st.st_size < 0) return (proven_sys_result_size_t){ PROVEN_ERR_IO, 0 };
        if ((uintmax_t)st.st_size > (uintmax_t)PROVEN_SIZE_MAX) return (proven_sys_result_size_t){ PROVEN_ERR_OVERFLOW, 0 };
        return (proven_sys_result_size_t){ PROVEN_OK, (size_t)st.st_size };
    }
    return (proven_sys_result_size_t){ PROVEN_ERR_IO, 0 };
#endif
}

#if defined(_WIN32) || defined(_WIN64)
/*
 * MoveFileExW answers ERROR_ACCESS_DENIED to every refusal of a replacement - measured on
 * Windows 11 (2026-09-11): a read-only destination, AND a destination another process holds
 * open with any sharing mode, FILE_SHARE_DELETE included. It never reported a sharing
 * violation. So its error cannot tell "protected" from "busy", and mapping it straight to
 * DENIED told a caller to give up on a file that was merely in use.
 *
 * This asks the destination itself, after the fact. It is a HEURISTIC - the state can
 * change between the failed rename and this probe - but each answer is what the file
 * says now:
 *   - READONLY attribute set                   -> DENIED (the user protected it)
 *   - opening it for DELETE hits a sharing
 *     violation                                -> BUSY   (someone holds it without DELETE sharing)
 *   - that open is itself ACCESS_DENIED        -> DENIED (an ACL, not a holder)
 *   - that open succeeds                       -> BUSY   (deletable yet not replaceable: a holder
 *                                                          that allowed DELETE sharing - measured)
 *   - anything else (gone, path trouble)       -> DENIED (the original answer, unrefined)
 * ACL-denied cases were not reproduced on the test machine: a deny-DELETE entry on the file
 * alone did not stop the replacement there (the directory's delete-child right won).
 */
/*
 * FILE_RENAME_INFO with the Flags member (the header calls the class FileRenameInfoEx).
 * Declared here because older mingw headers carry neither the class nor the flags.
 */
typedef struct {
    DWORD flags;
    HANDLE root_directory;
    DWORD file_name_length;
    WCHAR file_name[1];
} proven_rename_info_ex_t;
#define PROVEN_FILE_RENAME_INFO_EX_CLASS     22
#define PROVEN_FILE_RENAME_REPLACE_IF_EXISTS 0x1u
#define PROVEN_FILE_RENAME_POSIX_SEMANTICS   0x2u

/* 0 on success, else the Windows error. Renames through a handle on the SOURCE. */
static DWORD posix_rename_w(const wchar_t *wsrc, const wchar_t *wdest) {
#if defined(PROVEN_WIN_RENAME_LEGACY_ONLY)
    /* Test build: behave as Windows before 1809 does, so the fallback path gets run. */
    (void)wsrc; (void)wdest;
    return ERROR_INVALID_PARAMETER;
#else
    size_t name_bytes = wcslen(wdest) * sizeof(WCHAR);
    if (name_bytes > (DWORD)-1 - sizeof(proven_rename_info_ex_t)) return ERROR_FILENAME_EXCED_RANGE;
    DWORD info_size = (DWORD)(sizeof(proven_rename_info_ex_t) + name_bytes);
    proven_rename_info_ex_t *info = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, info_size);
    if (!info) return ERROR_NOT_ENOUGH_MEMORY;
    info->flags = PROVEN_FILE_RENAME_REPLACE_IF_EXISTS | PROVEN_FILE_RENAME_POSIX_SEMANTICS;
    info->root_directory = NULL;
    info->file_name_length = (DWORD)name_bytes;
    memcpy(info->file_name, wdest, name_bytes);

    DWORD e = 0;
    HANDLE h = CreateFileW(wsrc, DELETE | SYNCHRONIZE,
                           FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           NULL, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, NULL);
    if (h == INVALID_HANDLE_VALUE) {
        e = GetLastError();
    } else {
        if (!SetFileInformationByHandle(h, (FILE_INFO_BY_HANDLE_CLASS)PROVEN_FILE_RENAME_INFO_EX_CLASS,
                                        info, info_size)) {
            e = GetLastError();
        }
        CloseHandle(h);
    }
    HeapFree(GetProcessHeap(), 0, info);
    return e;
#endif
}

/* The answers that mean "this Windows or this volume does not know the POSIX rename" -
 * the ones, and the only ones, after which MoveFileExW is tried. */
static bool posix_rename_unsupported(DWORD e) {
    return e == ERROR_INVALID_PARAMETER || e == ERROR_INVALID_FUNCTION ||
           e == ERROR_NOT_SUPPORTED || e == ERROR_CALL_NOT_IMPLEMENTED ||
           e == ERROR_INVALID_LEVEL;
}

static proven_sys_fs_rename_result_t rename_denied_reason(const wchar_t *wdest) {
    DWORD attrs = GetFileAttributesW(wdest);
    if (attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_READONLY)) {
        return PROVEN_SYS_FS_RENAME_DENIED;
    }
    HANDLE probe = CreateFileW(wdest, DELETE,
                               FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                               NULL, OPEN_EXISTING, 0, NULL);
    if (probe != INVALID_HANDLE_VALUE) {
        CloseHandle(probe);
        return PROVEN_SYS_FS_RENAME_BUSY;
    }
    DWORD e = GetLastError();
    if (e == ERROR_SHARING_VIOLATION || e == ERROR_LOCK_VIOLATION) return PROVEN_SYS_FS_RENAME_BUSY;
    return PROVEN_SYS_FS_RENAME_DENIED;
}
#endif

proven_sys_fs_rename_result_t proven_sys_fs_rename_checked(const char *src, const char *dest) {
#if defined(_WIN32) || defined(_WIN64)
    wchar_t *wsrc = utf8_to_wide_alloc(src);
    wchar_t *wdest = utf8_to_wide_alloc(dest);
    if (!wsrc || !wdest) {
        if (wsrc) HeapFree(GetProcessHeap(), 0, wsrc);
        if (wdest) HeapFree(GetProcessHeap(), 0, wdest);
        /* Not `false`: that is 0, and 0 is RENAME_OK - a failed conversion reported success. */
        return PROVEN_SYS_FS_RENAME_ERROR;
    }
    /*
     * MOVEFILE_REPLACE_EXISTING, because MoveFileW fails outright when the destination
     * exists - and both whole-file atomic writes rename over their target, so on Windows
     * the FIRST write to a name succeeded and every write after it failed.
     *
     * Deliberately NOT fixed by deleting the destination first: that opens an interval
     * where the name does not exist at all, which is the one thing an atomic replacement
     * exists to prevent, and it destroys the old file if the rename then fails.
     *
     * Deliberately WITHOUT MOVEFILE_COPY_ALLOWED: that flag lets Windows fall back to a
     * copy-and-delete across volumes, which is not atomic and not what a caller asking for
     * an atomic replacement is asking for. Same-volume semantics stay, and a cross-volume
     * move keeps failing rather than silently becoming something weaker.
     *
     * The Windows error is preserved for diagnosis: HeapFree can overwrite the thread's
     * last-error value, so it is saved before the frees and restored after them.
     */
    /*
     * First the POSIX-semantics rename (Windows 10 1809+): it replaces a destination that a
     * reader holds open with delete sharing - as proven_fs_open does - and the reader keeps
     * the old bytes, which is what POSIX rename does. MoveFileExW refuses that case outright
     * (measured on Windows 11, 2026-09-11), so without this an atomic write failed whenever
     * anyone had the file open. Owner's decision: RFC-0008 Decision 2, option (b).
     *
     * Older Windows, and file systems that lack the semantics (FAT, exFAT, many network
     * shares), answer "unsupported" to it - and only then is MoveFileExW tried. Any other
     * answer is the real one and is not retried with a weaker primitive.
     */
    DWORD saved_error = posix_rename_w(wsrc, wdest);
    if (posix_rename_unsupported(saved_error)) {
        saved_error = MoveFileExW(wsrc, wdest, MOVEFILE_REPLACE_EXISTING) ? 0 : GetLastError();
    }
    proven_sys_fs_rename_result_t result = PROVEN_SYS_FS_RENAME_OK;
    if (saved_error == ERROR_SHARING_VIOLATION || saved_error == ERROR_LOCK_VIOLATION) {
        /* The POSIX rename says this plainly when the holder did not allow delete sharing. */
        result = PROVEN_SYS_FS_RENAME_BUSY;
    } else if (saved_error == ERROR_ACCESS_DENIED) {
        /* MoveFileExW says ACCESS_DENIED for "in use" too; the POSIX rename says it for a
         * read-only target. Asking the file settles both. */
        result = rename_denied_reason(wdest);
    } else if (saved_error == ERROR_FILE_NOT_FOUND || saved_error == ERROR_PATH_NOT_FOUND) {
        result = PROVEN_SYS_FS_RENAME_NOT_FOUND;
    } else if (saved_error == ERROR_NOT_SAME_DEVICE) {
        result = PROVEN_SYS_FS_RENAME_CROSS_DEVICE;
    } else if (saved_error != 0) {
        result = PROVEN_SYS_FS_RENAME_ERROR;
    }
    HeapFree(GetProcessHeap(), 0, wsrc);
    HeapFree(GetProcessHeap(), 0, wdest);
    if (saved_error != 0) SetLastError(saved_error);
    return result;
#else
    if (rename(src, dest) == 0) return PROVEN_SYS_FS_RENAME_OK;
    /* POSIX refuses on the DIRECTORY's permissions, not the file's - replacing a
     * read-only file is ordinary here and does not reach this branch at all. */
    if (errno == EACCES || errno == EPERM || errno == EROFS) return PROVEN_SYS_FS_RENAME_DENIED;
    if (errno == EBUSY || errno == ETXTBSY) return PROVEN_SYS_FS_RENAME_BUSY;
    if (errno == ENOENT || errno == ENOTDIR) return PROVEN_SYS_FS_RENAME_NOT_FOUND;
    if (errno == EXDEV) return PROVEN_SYS_FS_RENAME_CROSS_DEVICE;
    return PROVEN_SYS_FS_RENAME_ERROR;
#endif
}

bool proven_sys_fs_rename(const char *src, const char *dest) {
    return proven_sys_fs_rename_checked(src, dest) == PROVEN_SYS_FS_RENAME_OK;
}

proven_sys_fs_open_result_t proven_sys_fs_remove_checked(const char *path) {
#if defined(_WIN32) || defined(_WIN64)
    wchar_t *wpath = utf8_to_wide_alloc(path);
    if (!wpath) return PROVEN_SYS_FS_OPEN_ERROR;
    bool success = DeleteFileW(wpath) != 0;
    DWORD e = success ? 0 : GetLastError();   /* before the free: HeapFree clobbers it */
    if (!success && e == ERROR_ACCESS_DENIED) {
        /* A directory is ACCESS_DENIED to DeleteFileW. POSIX remove() deletes an empty
         * directory, and so does this: RemoveDirectoryW, which also removes a directory
         * symlink or junction itself rather than what it points to. */
        DWORD attr = GetFileAttributesW(wpath);
        if (attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY)) {
            success = RemoveDirectoryW(wpath) != 0;
            e = success ? 0 : GetLastError();
        }
    }
    HeapFree(GetProcessHeap(), 0, wpath);
    if (success) return PROVEN_SYS_FS_OPEN_OK;
    SetLastError(e);
    /* A read-only file is ACCESS_DENIED here, and that is the case POSIX does not have. */
    if (e == ERROR_ACCESS_DENIED) return PROVEN_SYS_FS_OPEN_DENIED;
    if (e == ERROR_FILE_NOT_FOUND || e == ERROR_PATH_NOT_FOUND) return PROVEN_SYS_FS_OPEN_NOT_FOUND;
    if (e == ERROR_SHARING_VIOLATION || e == ERROR_LOCK_VIOLATION) return PROVEN_SYS_FS_OPEN_BUSY;
    if (e == ERROR_DIR_NOT_EMPTY) return PROVEN_SYS_FS_OPEN_NOT_EMPTY;
    return PROVEN_SYS_FS_OPEN_ERROR;
#else
    if (remove(path) == 0) return PROVEN_SYS_FS_OPEN_OK;
    /* A directory that still holds entries: ENOTEMPTY, or EEXIST where POSIX allows it. */
    if (errno == ENOTEMPTY || errno == EEXIST) return PROVEN_SYS_FS_OPEN_NOT_EMPTY;
    if (errno == ENOENT || errno == ENOTDIR) return PROVEN_SYS_FS_OPEN_NOT_FOUND;
    if (errno == EACCES || errno == EPERM || errno == EROFS) return PROVEN_SYS_FS_OPEN_DENIED;
    if (errno == EBUSY || errno == ETXTBSY) return PROVEN_SYS_FS_OPEN_BUSY;
    return PROVEN_SYS_FS_OPEN_ERROR;
#endif
}

bool proven_sys_fs_remove(const char *path) {
    return proven_sys_fs_remove_checked(path) == PROVEN_SYS_FS_OPEN_OK;
}

/*
 * Why a path call was refused. The codes are the ones a caller can act on; everything else is
 * ERROR. EXISTS is in the list for the calls that create a name (mkdir, link) - a call for
 * which the platform's "exists" means something else must take it out before coming here.
 */
#if defined(_WIN32) || defined(_WIN64)
static proven_sys_fs_open_result_t path_refusal(DWORD e) {
    if (e == ERROR_FILE_NOT_FOUND || e == ERROR_PATH_NOT_FOUND) return PROVEN_SYS_FS_OPEN_NOT_FOUND;
    if (e == ERROR_ACCESS_DENIED || e == ERROR_WRITE_PROTECT) return PROVEN_SYS_FS_OPEN_DENIED;
    if (e == ERROR_SHARING_VIOLATION || e == ERROR_LOCK_VIOLATION) return PROVEN_SYS_FS_OPEN_BUSY;
    if (e == ERROR_ALREADY_EXISTS || e == ERROR_FILE_EXISTS) return PROVEN_SYS_FS_OPEN_EXISTS;
    if (e == ERROR_DIR_NOT_EMPTY) return PROVEN_SYS_FS_OPEN_NOT_EMPTY;
    if (e == ERROR_NOT_SAME_DEVICE) return PROVEN_SYS_FS_OPEN_CROSS_DEVICE;
    return PROVEN_SYS_FS_OPEN_ERROR;
}
#else
static proven_sys_fs_open_result_t path_refusal(int e) {
    if (e == ENOENT || e == ENOTDIR) return PROVEN_SYS_FS_OPEN_NOT_FOUND;
    if (e == EACCES || e == EPERM || e == EROFS) return PROVEN_SYS_FS_OPEN_DENIED;
    if (e == EBUSY || e == ETXTBSY) return PROVEN_SYS_FS_OPEN_BUSY;
    if (e == EEXIST) return PROVEN_SYS_FS_OPEN_EXISTS;
    if (e == ENOTEMPTY) return PROVEN_SYS_FS_OPEN_NOT_EMPTY;
    if (e == EXDEV) return PROVEN_SYS_FS_OPEN_CROSS_DEVICE;
    return PROVEN_SYS_FS_OPEN_ERROR;
}
#endif

proven_sys_fs_open_result_t proven_sys_fs_mkdir_checked(const char *path) {
#if defined(_WIN32) || defined(_WIN64)
    wchar_t *wpath = utf8_to_wide_alloc(path);
    if (!wpath) return PROVEN_SYS_FS_OPEN_ERROR;
    bool success = CreateDirectoryW(wpath, NULL) != 0;
    DWORD e = success ? 0 : GetLastError();   /* before the free: HeapFree clobbers it */
    HeapFree(GetProcessHeap(), 0, wpath);
    if (success) return PROVEN_SYS_FS_OPEN_OK;
    SetLastError(e);
    return path_refusal(e);
#else
    if (mkdir(path, 0755) == 0) return PROVEN_SYS_FS_OPEN_OK;
    return path_refusal(errno);
#endif
}

proven_sys_fs_open_result_t proven_sys_fs_mkdir_private(const char *path) {
#if defined(_WIN32) || defined(_WIN64)
    return proven_sys_fs_mkdir_checked(path);
#else
    if (mkdir(path, 0700) == 0) return PROVEN_SYS_FS_OPEN_OK;
    return path_refusal(errno);
#endif
}

proven_sys_fs_open_result_t proven_sys_fs_mkdir_owner_only(const char *path) {
#if defined(_WIN32) || defined(_WIN64)
    pv_owner_only_t oo;
    SECURITY_ATTRIBUTES sa = { sizeof sa, pv_owner_only_sd(&oo, true), FALSE };
    if (!sa.lpSecurityDescriptor) return PROVEN_SYS_FS_OPEN_ERROR;
    wchar_t *wpath = utf8_to_wide_alloc(path);
    if (!wpath) return PROVEN_SYS_FS_OPEN_ERROR;
    const bool success = CreateDirectoryW(wpath, &sa) != 0;
    const DWORD e = success ? 0 : GetLastError();
    HeapFree(GetProcessHeap(), 0, wpath);
    if (success) return PROVEN_SYS_FS_OPEN_OK;
    SetLastError(e);
    return path_refusal(e);
#else
    if (mkdir(path, 0700) == 0) return PROVEN_SYS_FS_OPEN_OK;
    return path_refusal(errno);
#endif
}

proven_sys_fs_open_result_t proven_sys_fs_make_owner_only(const char *path) {
#if defined(_WIN32) || defined(_WIN64)
    wchar_t *wpath = utf8_to_wide_alloc(path);
    if (!wpath) return PROVEN_SYS_FS_OPEN_ERROR;
    const DWORD a = GetFileAttributesW(wpath);
    pv_owner_only_t oo;
    SECURITY_DESCRIPTOR *sd = a == INVALID_FILE_ATTRIBUTES ? NULL : pv_owner_only_sd(&oo, (a & FILE_ATTRIBUTE_DIRECTORY) != 0);
    DWORD e = a == INVALID_FILE_ATTRIBUTES ? GetLastError() : sd ? (DWORD)0 : (DWORD)ERROR_INVALID_FUNCTION;
    /* SetFileSecurityW sets this one object: unlike SetNamedSecurityInfoW it does not carry the new
     * entries down into what a directory holds (measured 2026-12-11), as chmod does not. */
    if (e == 0 && !SetFileSecurityW(wpath, OWNER_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION |
                                    PROTECTED_DACL_SECURITY_INFORMATION, sd)) e = GetLastError();
    HeapFree(GetProcessHeap(), 0, wpath);
    if (e == 0) return PROVEN_SYS_FS_OPEN_OK;
    SetLastError(e);
    return open_reason(e);
#else
    struct stat st;
    if (stat(path, &st) != 0) return open_reason(errno);
    if (chmod(path, st.st_mode & 0700) != 0) return open_reason(errno);
    return PROVEN_SYS_FS_OPEN_OK;
#endif
}

proven_sys_fs_open_result_t proven_sys_fs_is_owner_only(proven_sys_file_handle_t handle, bool *out) {
    *out = false;
#if defined(_WIN32) || defined(_WIN64)
    return pv_judge_handle((HANDLE)handle.handle, out);
#else
    struct stat st;
    if (fstat(handle.fd, &st) != 0) return open_reason(errno);
    *out = st.st_uid == geteuid() && (st.st_mode & 077) == 0;
    return PROVEN_SYS_FS_OPEN_OK;
#endif
}

proven_sys_fs_open_result_t proven_sys_fs_path_is_owner_only(const char *path, bool *out) {
    *out = false;
#if defined(_WIN32) || defined(_WIN64)
    wchar_t *wpath = utf8_to_wide_alloc(path);
    if (!wpath) return PROVEN_SYS_FS_OPEN_ERROR;
    HANDLE h = CreateFileW(wpath, READ_CONTROL, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
                           OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL);
    const DWORD e = h == INVALID_HANDLE_VALUE ? GetLastError() : 0;
    HeapFree(GetProcessHeap(), 0, wpath);
    if (h == INVALID_HANDLE_VALUE) return open_reason(e);
    const proven_sys_fs_open_result_t r = pv_judge_handle(h, out);
    CloseHandle(h);
    return r;
#else
    struct stat st;
    if (stat(path, &st) != 0) return open_reason(errno);
    *out = st.st_uid == geteuid() && (st.st_mode & 077) == 0;
    return PROVEN_SYS_FS_OPEN_OK;
#endif
}

bool proven_sys_fs_temp_dir(char *out, size_t cap, size_t *len) {
#if defined(_WIN32) || defined(_WIN64)
    /* GetTempPath2W (Windows 10 20348, 11) differs for services; looked up, as it may not be there. */
    typedef DWORD (WINAPI *temp_path_fn)(DWORD, LPWSTR);
    wchar_t w[MAX_PATH + 2];
    const HMODULE k = GetModuleHandleW(L"kernel32.dll");
    union { FARPROC raw; temp_path_fn fn; } two = { .raw = k ? GetProcAddress(k, "GetTempPath2W") : NULL };
    DWORD n = two.raw ? two.fn((DWORD)(sizeof w / sizeof w[0]), w) : GetTempPathW((DWORD)(sizeof w / sizeof w[0]), w);
    if (n == 0 || n >= sizeof w / sizeof w[0]) return false;
    while (n > 3 && (w[n - 1] == L'\\' || w[n - 1] == L'/')) --n;
    const int k8 = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, w, (int)n, out, (int)(cap > 0x7fffffff ? 0x7fffffff : cap), NULL, NULL);
    if (k8 <= 0) return false;
    *len = (size_t)k8;
    return true;
#else
    const char *d = getenv("TMPDIR");
    if (!d || d[0] != '/') d = "/tmp";
    size_t n = strlen(d);
    while (n > 1 && d[n - 1] == '/') --n;
    if (n > cap) return false;
    memcpy(out, d, n);
    *len = n;
    return true;
#endif
}

bool proven_sys_fs_mkdir(const char *path) {
    return proven_sys_fs_mkdir_checked(path) == PROVEN_SYS_FS_OPEN_OK;
}

proven_sys_fs_open_result_t proven_sys_fs_rmdir_checked(const char *path) {
#if defined(_WIN32) || defined(_WIN64)
    wchar_t *wpath = utf8_to_wide_alloc(path);
    if (!wpath) return PROVEN_SYS_FS_OPEN_ERROR;
    bool success = RemoveDirectoryW(wpath) != 0;
    DWORD e = success ? 0 : GetLastError();
    HeapFree(GetProcessHeap(), 0, wpath);
    if (success) return PROVEN_SYS_FS_OPEN_OK;
    SetLastError(e);
    return path_refusal(e);
#else
    if (rmdir(path) == 0) return PROVEN_SYS_FS_OPEN_OK;
    /* POSIX lets a directory that is not empty answer EEXIST instead of ENOTEMPTY. */
    if (errno == EEXIST) return PROVEN_SYS_FS_OPEN_NOT_EMPTY;
    return path_refusal(errno);
#endif
}

bool proven_sys_fs_rmdir(const char *path) {
    return proven_sys_fs_rmdir_checked(path) == PROVEN_SYS_FS_OPEN_OK;
}

#if defined(_WIN32) || defined(_WIN64)
/* A directory listing on Windows: a handle read in blocks of FILE_ID_BOTH_DIR_INFO, which carries each
 * entry's file id; the volume serial number is the directory's, read once. */
#define WIN_DIR_BUF 65536u
typedef struct {
    HANDLE h;
    unsigned long long dev;
    bool first, done, ids;
    const unsigned char *entry;   /* the next entry in buf, or NULL: read the next block */
    char *utf8_name;
    size_t utf8_cap;
    _Alignas(8) unsigned char buf[WIN_DIR_BUF];
} win_dir_t;

static proven_sys_dir_handle_t win_dir_from_handle(HANDLE h) {
    win_dir_t *wd = HeapAlloc(GetProcessHeap(), 0, sizeof *wd);
    if (!wd) { CloseHandle(h); return (proven_sys_dir_handle_t){ .internal = NULL }; }
    BY_HANDLE_FILE_INFORMATION info;
    wd->h = h;
    wd->dev = GetFileInformationByHandle(h, &info) ? (unsigned long long)info.dwVolumeSerialNumber : 0;
    wd->first = true;
    wd->done = false;
    wd->ids = true;
    wd->entry = NULL;
    wd->utf8_name = NULL;
    wd->utf8_cap = 0;
    return (proven_sys_dir_handle_t){ .internal = wd };
}
#endif

proven_sys_dir_handle_t proven_sys_fs_dir_open(const char *path) {
#if defined(_WIN32) || defined(_WIN64)
    /* By handle, not FindFirstFileW: the handle's listing carries each entry's file id (RFC-0070 Q5). */
    wchar_t *w = utf8_to_wide_alloc(path);
    if (!w) return (proven_sys_dir_handle_t){ .internal = NULL };
    HANDLE h = CreateFileW(w, FILE_LIST_DIRECTORY | FILE_READ_ATTRIBUTES | SYNCHRONIZE,
                           FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING,
                           FILE_FLAG_BACKUP_SEMANTICS, NULL);
    HeapFree(GetProcessHeap(), 0, w);
    if (h == INVALID_HANDLE_VALUE) return (proven_sys_dir_handle_t){ .internal = NULL };
    FILE_ATTRIBUTE_TAG_INFO t;
    if (!GetFileInformationByHandleEx(h, FileAttributeTagInfo, &t, sizeof t) || !(t.FileAttributes & FILE_ATTRIBUTE_DIRECTORY)) {
        CloseHandle(h);   /* backup semantics opens a file as well: a file is not a directory to list */
        return (proven_sys_dir_handle_t){ .internal = NULL };
    }
    return win_dir_from_handle(h);
#else
    return posix_dir_wrap(opendir(path));
#endif
}

proven_sys_dir_handle_t proven_sys_fs_dir_open_at(proven_sys_dir_handle_t parent, const char *name) {
#if defined(_WIN32) || defined(_WIN64)
    (void)parent; (void)name;
    return (proven_sys_dir_handle_t){ .internal = NULL };
#else
    if (!parent.internal || !name) return (proven_sys_dir_handle_t){ .internal = NULL };
    int pfd = dirfd(POSIX_DIR(parent));
    if (pfd < 0) return (proven_sys_dir_handle_t){ .internal = NULL };

    /* O_NOFOLLOW is the whole point: if `name` is a symlink now (whatever it was when it
     * was listed), the open fails rather than following it out of the tree. */
    int fd = openat(pfd, name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (fd < 0) return (proven_sys_dir_handle_t){ .internal = NULL };

    DIR *d = fdopendir(fd);
    if (!d) { close(fd); return (proven_sys_dir_handle_t){ .internal = NULL }; }
    return posix_dir_wrap(d);
#endif
}

bool proven_sys_fs_dir_supports_open_at(void) {
#if defined(_WIN32) || defined(_WIN64)
    return false;
#else
    return true;
#endif
}

bool proven_sys_fs_dir_ids(proven_sys_dir_handle_t handle, unsigned long long *dev, unsigned long long *ino) {
#if defined(_WIN32) || defined(_WIN64)
    (void)handle; (void)dev; (void)ino;
    return false;
#else
    if (!handle.internal) return false;
    int fd = dirfd(POSIX_DIR(handle));
    if (fd < 0) return false;
    struct stat st;
    if (fstat(fd, &st) != 0) return false;
    if (dev) *dev = (unsigned long long)st.st_dev;
    if (ino) *ino = (unsigned long long)st.st_ino;
    return true;
#endif
}

void proven_sys_fs_dir_close(proven_sys_dir_handle_t handle) {
    if (!handle.internal) return;
#if defined(_WIN32) || defined(_WIN64)
    win_dir_t *wd = handle.internal;
    CloseHandle(wd->h);
    if (wd->utf8_name) HeapFree(GetProcessHeap(), 0, wd->utf8_name);
    HeapFree(GetProcessHeap(), 0, wd);
#else
    closedir(POSIX_DIR(handle));
    free(handle.internal);
#endif
}

int proven_sys_fs_dir_step(proven_sys_dir_handle_t handle, proven_sys_dir_entry_t *out_entry) {
    if (!handle.internal || !out_entry) return -1;
#if defined(_WIN32) || defined(_WIN64)
    win_dir_t *wd = handle.internal;
    for (;;) {
        if (!wd->entry) {
            if (wd->done) return 0;
            const FILE_INFO_BY_HANDLE_CLASS cls = wd->ids ? (wd->first ? FileIdBothDirectoryRestartInfo : FileIdBothDirectoryInfo)
                                                          : (wd->first ? FileFullDirectoryRestartInfo : FileFullDirectoryInfo);
            if (!GetFileInformationByHandleEx(wd->h, cls, wd->buf, WIN_DIR_BUF)) {
                const DWORD e = GetLastError();
                if (e == ERROR_NO_MORE_FILES) { wd->done = true; return 0; }
                /* A file system without the id class (some network ones): the same listing without ids. */
                if (wd->ids && wd->first && (e == ERROR_INVALID_PARAMETER || e == ERROR_NOT_SUPPORTED || e == ERROR_INVALID_LEVEL)) {
                    wd->ids = false;
                    continue;
                }
                return -1;
            }
            wd->first = false;
            wd->entry = wd->buf;
        }
        const unsigned char *e = wd->entry;
        ULONG next, attrs, name_bytes;
        LARGE_INTEGER eof, id = { 0 };
        const WCHAR *name;
        if (wd->ids) {
            const FILE_ID_BOTH_DIR_INFO *x = (const FILE_ID_BOTH_DIR_INFO *)e;
            next = x->NextEntryOffset; attrs = x->FileAttributes; eof = x->EndOfFile; id = x->FileId;
            name = x->FileName; name_bytes = x->FileNameLength;
        } else {
            const FILE_FULL_DIR_INFO *x = (const FILE_FULL_DIR_INFO *)e;
            next = x->NextEntryOffset; attrs = x->FileAttributes; eof = x->EndOfFile;
            name = x->FileName; name_bytes = x->FileNameLength;
        }
        wd->entry = next ? e + next : NULL;
        const int wlen = (int)(name_bytes / sizeof(WCHAR));   /* counted, not terminated */
        if ((wlen == 1 && name[0] == L'.') || (wlen == 2 && name[0] == L'.' && name[1] == L'.')) continue;

        out_entry->is_symlink = (attrs & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
        out_entry->is_dir = (attrs & FILE_ATTRIBUTE_DIRECTORY) != 0;
        out_entry->is_regular = !out_entry->is_dir && !out_entry->is_symlink;
        const uint64_t sz = (uint64_t)eof.QuadPart;
        out_entry->size = out_entry->is_dir ? 0 : sz > (uint64_t)PROVEN_SIZE_MAX ? PROVEN_SIZE_MAX : (size_t)sz;
        out_entry->dev = wd->dev;
        out_entry->ino = (unsigned long long)id.QuadPart;

        /* UTF-16 to UTF-8 with WC_ERR_INVALID_CHARS: NTFS allows a lone surrogate in a name, and without
         * the flag it became U+FFFD - a name that, opened, reaches a different file or none (RFC-0009
         * D-003). Such an entry is reported, not renamed. */
        const int need = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, name, wlen, NULL, 0, NULL, NULL);
        if (need <= 0) {
            if (GetLastError() == ERROR_NO_UNICODE_TRANSLATION) { out_entry->name = NULL; out_entry->name_len = 0; return 2; }
            return -1;
        }
        if (!wd->utf8_name || wd->utf8_cap < (size_t)need) {
            if (wd->utf8_name) HeapFree(GetProcessHeap(), 0, wd->utf8_name);
            wd->utf8_name = HeapAlloc(GetProcessHeap(), 0, (size_t)need);
            wd->utf8_cap = wd->utf8_name ? (size_t)need : 0;
            if (!wd->utf8_name) return -1;
        }
        if (WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, name, wlen, wd->utf8_name, need, NULL, NULL) != need) return -1;
        out_entry->name_len = (size_t)need;
        out_entry->name = wd->utf8_name;
        return 1;
    }
#else
    DIR *d = POSIX_DIR(handle);
    const unsigned long long dir_dev = ((posix_dir_t *)handle.internal)->dev;
    struct dirent *entry;
    /* readdir() returns NULL for both end-of-directory and failure. errno is the only
     * thing that tells them apart, and it is only meaningful if we clear it first. */
    errno = 0;
    while ((entry = readdir(d)) != NULL) {
        if (entry->d_name[0] == '.') {
            if (entry->d_name[1] == '\0' || (entry->d_name[1] == '.' && entry->d_name[2] == '\0')) continue;
        }
        out_entry->name = entry->d_name;
        out_entry->name_len = strlen(entry->d_name);
        out_entry->dev = dir_dev;
        out_entry->ino = (unsigned long long)entry->d_ino;

        struct stat st;
        /*
         * FOLLOW the symlink, the way stat() does.
         *
         * With AT_SYMLINK_NOFOLLOW a symlink pointing at a perfectly ordinary file came
         * back as "not a regular file", while proven_fs_stat on the same path said FILE -
         * so a caller filtering a listing on `type == FILE` skipped files it could open and
         * read. Two answers to the same question is worse than either answer. A dangling
         * link fails the follow and lands in the fallback below, which reports OTHER: it
         * cannot be opened, so calling it a file would be the lie that started this.
         */
#if defined(DT_UNKNOWN) && defined(DT_LNK) && defined(DT_DIR) && defined(DT_REG)
        /*
         * readdir's d_type already says what most entries are (RFC-0009 P-102): it cost two
         * metadata calls per entry to learn it again, about 40% of a listing. Anything d_type
         * names that is not a link is exactly that - no symlink to follow - so a directory or
         * a special file needs no call at all, and a regular file one, for its size. Only a
         * link, or a filesystem that does not fill d_type in (DT_UNKNOWN), takes both.
         */
        unsigned char dt = entry->d_type;
        if (dt == DT_DIR) {
            out_entry->is_symlink = false;
            out_entry->is_dir = true;
            out_entry->is_regular = false;
            out_entry->size = 0;
            return 1;
        }
        if (dt != DT_UNKNOWN && dt != DT_LNK && dt != DT_REG) {
            out_entry->is_symlink = false;   /* a FIFO, socket or device */
            out_entry->is_dir = false;
            out_entry->is_regular = false;
            out_entry->size = 0;
            return 1;
        }
        if (dt == DT_REG) {
            out_entry->is_symlink = false;
        } else
#endif
        {
            struct stat lst;
            out_entry->is_symlink = (fstatat(dirfd(d), entry->d_name, &lst, AT_SYMLINK_NOFOLLOW) == 0) &&
                                    S_ISLNK(lst.st_mode);
        }

        if (fstatat(dirfd(d), entry->d_name, &st, 0) == 0) {
            out_entry->is_dir = S_ISDIR(st.st_mode);
            out_entry->is_regular = S_ISREG(st.st_mode) != 0;
            if (S_ISREG(st.st_mode)) {
                if (st.st_size < 0) out_entry->size = 0;
                else if ((uintmax_t)st.st_size > (uintmax_t)PROVEN_SIZE_MAX) out_entry->size = PROVEN_SIZE_MAX;
                else out_entry->size = (size_t)st.st_size;
            } else {
                out_entry->size = 0;
            }
        } else {
            out_entry->is_dir = false;      // Fallback: we do not know what it is,
            out_entry->is_regular = false;  // so we must not claim it is a file.
            out_entry->size = 0;
        }
        return 1;
    }
    return (errno != 0) ? -1 : 0;
#endif
}

bool proven_sys_fs_dir_next(proven_sys_dir_handle_t handle, proven_sys_dir_entry_t *out_entry) {
    return proven_sys_fs_dir_step(handle, out_entry) == 1;
}

proven_sys_fs_open_result_t proven_sys_fs_chmod_checked(const char *path, unsigned int perms) {
#if defined(_WIN32) || defined(_WIN64)
    wchar_t *wpath = utf8_to_wide_alloc(path);
    if (!wpath) return PROVEN_SYS_FS_OPEN_ERROR;
    DWORD e = 0;
    DWORD attr = GetFileAttributesW(wpath);
    if (attr == INVALID_FILE_ATTRIBUTES) {
        e = GetLastError();
    } else {
        // Logic: If Owner-W (bit 7) is missing, set ReadOnly
        if (!(perms & 0200)) attr |= FILE_ATTRIBUTE_READONLY;
        else attr &= (DWORD)~((DWORD)FILE_ATTRIBUTE_READONLY);
        if (!SetFileAttributesW(wpath, attr)) e = GetLastError();
    }
    HeapFree(GetProcessHeap(), 0, wpath);
    if (e == 0) return PROVEN_SYS_FS_OPEN_OK;
    SetLastError(e);
    return path_refusal(e);
#else
    if (chmod(path, perms) == 0) return PROVEN_SYS_FS_OPEN_OK;
    return path_refusal(errno);
#endif
}

bool proven_sys_fs_chmod(const char *path, unsigned int perms) {
    return proven_sys_fs_chmod_checked(path, perms) == PROVEN_SYS_FS_OPEN_OK;
}

bool proven_sys_fs_fchmod(proven_sys_file_handle_t handle, unsigned int perms) {
#if defined(_WIN32) || defined(_WIN64)
    if (!handle.handle) return false;
    HANDLE h = (HANDLE)handle.handle;
    FILE_BASIC_INFO info;
    if (!GetFileInformationByHandleEx(h, FileBasicInfo, &info, sizeof info)) return false;

    /* Same mapping as the pathname form: the owner-write bit is the only one Windows
     * has anywhere to put. This is not an ACL and does not pretend to be one. */
    if (!(perms & 0200u)) info.FileAttributes |= FILE_ATTRIBUTE_READONLY;
    else info.FileAttributes &= (DWORD)~((DWORD)FILE_ATTRIBUTE_READONLY);
    if (info.FileAttributes == 0) info.FileAttributes = FILE_ATTRIBUTE_NORMAL;

    return SetFileInformationByHandle(h, FileBasicInfo, &info, sizeof info) != 0;
#else
    if (handle.fd < 0) return false;
    return fchmod(handle.fd, (mode_t)perms) == 0;
#endif
}

proven_sys_fs_open_result_t proven_sys_fs_lock_checked(proven_sys_file_handle_t handle, int type, bool wait) {
#if defined(_WIN32) || defined(_WIN64)
    if (!handle.handle) return PROVEN_SYS_FS_OPEN_ERROR;
    HANDLE h = (HANDLE)handle.handle;
    OVERLAPPED ov = {0};
    DWORD flags = (type == 1) ? LOCKFILE_EXCLUSIVE_LOCK : 0;
    if (!wait) flags |= LOCKFILE_FAIL_IMMEDIATELY;

    if (type == 2) {
        return UnlockFileEx(h, 0, 0xFFFFFFFF, 0xFFFFFFFF, &ov) != 0 ? PROVEN_SYS_FS_OPEN_OK : PROVEN_SYS_FS_OPEN_ERROR;
    }
    if (LockFileEx(h, flags, 0, 0xFFFFFFFF, 0xFFFFFFFF, &ov) != 0) return PROVEN_SYS_FS_OPEN_OK;
    /* With LOCKFILE_FAIL_IMMEDIATELY a lock someone else holds is ERROR_LOCK_VIOLATION. */
    return GetLastError() == ERROR_LOCK_VIOLATION ? PROVEN_SYS_FS_OPEN_BUSY : PROVEN_SYS_FS_OPEN_ERROR;
#else
    if (handle.fd < 0) return PROVEN_SYS_FS_OPEN_ERROR;
    int fd = handle.fd;
    struct flock fl = {0};
    if (type == 0) fl.l_type = F_RDLCK;
    else if (type == 1) fl.l_type = F_WRLCK;
    else fl.l_type = F_UNLCK;
    fl.l_whence = SEEK_SET;
    fl.l_start = 0;
    fl.l_len = 0;
    int cmd = wait ? F_SETLKW : F_SETLK;
    if (fcntl(fd, cmd, &fl) == 0) return PROVEN_SYS_FS_OPEN_OK;
    /* F_SETLK answers EAGAIN or EACCES - POSIX allows either - when another process holds a
     * conflicting lock. F_SETLKW never does: it waits. */
    if (!wait && (errno == EAGAIN || errno == EACCES)) return PROVEN_SYS_FS_OPEN_BUSY;
    return PROVEN_SYS_FS_OPEN_ERROR;
#endif
}

bool proven_sys_fs_lock(proven_sys_file_handle_t handle, int type, bool wait) {
    return proven_sys_fs_lock_checked(handle, type, wait) == PROVEN_SYS_FS_OPEN_OK;
}

#if !defined(_WIN32) && !defined(_WIN64)
/* One struct stat into the platform's record: the path form, the _at form and the handle forms
 * all answer through here. False for a regular file too large for size_t. */
static bool posix_fill_stat(const struct stat *st, proven_sys_fs_stat_t *out) {
    if (S_ISREG(st->st_mode)) {
        if (st->st_size < 0 || (uintmax_t)st->st_size > (uintmax_t)PROVEN_SIZE_MAX) return false;
        out->size = (size_t)st->st_size;
    } else {
        out->size = 0;
    }
    out->is_dir = S_ISDIR(st->st_mode);
    out->is_regular = S_ISREG(st->st_mode) != 0;
    out->is_link = S_ISLNK(st->st_mode) != 0;
    out->mode = (unsigned int)st->st_mode;
    out->mtime = (long long)st->st_mtime;
    out->atime = (long long)st->st_atime;
    out->ctime = (long long)st->st_ctime;
#if defined(__APPLE__)
    out->mtime_ns = (unsigned int)st->st_mtimespec.tv_nsec;
    out->atime_ns = (unsigned int)st->st_atimespec.tv_nsec;
    out->ctime_ns = (unsigned int)st->st_ctimespec.tv_nsec;
#else
    out->mtime_ns = (unsigned int)st->st_mtim.tv_nsec;
    out->atime_ns = (unsigned int)st->st_atim.tv_nsec;
    out->ctime_ns = (unsigned int)st->st_ctim.tv_nsec;
#endif
    out->dev = (unsigned long long)st->st_dev;
    out->ino = (unsigned long long)st->st_ino;
    out->uid = (unsigned long long)st->st_uid;
    out->gid = (unsigned long long)st->st_gid;
    out->nlink = (unsigned long long)st->st_nlink;
    return true;
}
#endif

#if defined(_WIN32) || defined(_WIN64)
static bool pv_fill_stat(HANDLE h, proven_sys_fs_stat_t *out);   /* with the calls under a handle, below */
#endif

proven_sys_fs_stat_result_t proven_sys_fs_stat_checked(const char *path, proven_sys_fs_stat_t *out_stat) {
    if (!path || !out_stat) return PROVEN_SYS_FS_STAT_ERROR;
#if defined(_WIN32) || defined(_WIN64)
    wchar_t *wpath = utf8_to_wide_alloc(path);
    if (!wpath) return PROVEN_SYS_FS_STAT_ERROR;
    
    // We use CreateFileW + GetFileInformationByHandle to get Volume/File ID for identity
    // FILE_FLAG_BACKUP_SEMANTICS is required to open directories
    HANDLE h = CreateFileW(wpath, 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, 
                           NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_BACKUP_SEMANTICS, NULL);
    /* Read the error BEFORE the free. HeapFree can overwrite the thread's last-error value,
     * and "the file is not there" would then be indistinguishable from "the lookup failed" -
     * which is the whole distinction this function exists to make. A missing target
     * misreported as a failed lookup makes internal_write_file_atomic refuse to create a
     * file it should have created. */
    DWORD open_error = (h == INVALID_HANDLE_VALUE) ? GetLastError() : 0;
    HeapFree(GetProcessHeap(), 0, wpath);
    if (h == INVALID_HANDLE_VALUE) {
        return (open_error == ERROR_FILE_NOT_FOUND || open_error == ERROR_PATH_NOT_FOUND ||
                open_error == ERROR_INVALID_NAME)
            ? PROVEN_SYS_FS_STAT_NOT_FOUND : PROVEN_SYS_FS_STAT_ERROR;
    }

    /* One record for every stat form (RFC-0070): pv_fill_stat, with the access and change times and
     * the link count. Opened following a link, so is_link is false here. */
    const bool filled = pv_fill_stat(h, out_stat);
    CloseHandle(h);
    if (!filled) return PROVEN_SYS_FS_STAT_ERROR;
    out_stat->is_link = false;
    return PROVEN_SYS_FS_STAT_OK;
#else
    struct stat st;
    if (stat(path, &st) != 0) {
        /* "It is not there" and "I could not find out" are different answers, and a caller
         * about to overwrite a file needs them apart. */
        return (errno == ENOENT || errno == ENOTDIR)
            ? PROVEN_SYS_FS_STAT_NOT_FOUND : PROVEN_SYS_FS_STAT_ERROR;
    }
    return posix_fill_stat(&st, out_stat) ? PROVEN_SYS_FS_STAT_OK : PROVEN_SYS_FS_STAT_ERROR;
#endif
}

bool proven_sys_fs_stat(const char *path, proven_sys_fs_stat_t *out_stat) {
    return proven_sys_fs_stat_checked(path, out_stat) == PROVEN_SYS_FS_STAT_OK;
}

proven_sys_fs_open_result_t proven_sys_fs_link_checked(const char *oldpath, const char *newpath) {
#if defined(_WIN32) || defined(_WIN64)
    wchar_t *wold = utf8_to_wide_alloc(oldpath);
    wchar_t *wnew = utf8_to_wide_alloc(newpath);
    if (!wold || !wnew) {
        if (wold) HeapFree(GetProcessHeap(), 0, wold);
        if (wnew) HeapFree(GetProcessHeap(), 0, wnew);
        return PROVEN_SYS_FS_OPEN_ERROR;
    }
    bool success = CreateHardLinkW(wnew, wold, NULL) != 0;
    DWORD e = success ? 0 : GetLastError();
    HeapFree(GetProcessHeap(), 0, wold);
    HeapFree(GetProcessHeap(), 0, wnew);
    if (success) return PROVEN_SYS_FS_OPEN_OK;
    SetLastError(e);
    return path_refusal(e);
#else
    if (link(oldpath, newpath) == 0) return PROVEN_SYS_FS_OPEN_OK;
    return path_refusal(errno);
#endif
}

bool proven_sys_fs_link(const char *oldpath, const char *newpath) {
    return proven_sys_fs_link_checked(oldpath, newpath) == PROVEN_SYS_FS_OPEN_OK;
}

proven_sys_fs_open_result_t proven_sys_fs_symlink_checked(const char *target, const char *linkpath) {
#if defined(_WIN32) || defined(_WIN64)
    wchar_t *wtarget = utf8_to_wide_plain(target);   /* stored as written, never made absolute */
    wchar_t *wlink = utf8_to_wide_alloc(linkpath);
    if (!wtarget || !wlink) {
        if (wtarget) HeapFree(GetProcessHeap(), 0, wtarget);
        if (wlink) HeapFree(GetProcessHeap(), 0, wlink);
        return PROVEN_SYS_FS_OPEN_ERROR;
    }
    for (wchar_t *p = wtarget; *p; ++p) {
        if (*p == L'/') *p = L'\\';
    }

    /* Where the link will look: an absolute target as it is; a relative one from the directory
     * that will hold the link. The probe is built in UTF-8 and handed to utf8_to_wide_alloc,
     * which normalises it with GetFullPathNameW BEFORE adding any \\?\ prefix - a \\?\ path
     * is taken literally, so joining a relative "..\\dir" onto an already-prefixed long link
     * path made the probe fail and a directory get a FILE link (code review). */
    bool absolute = target[0] == '\\' || target[0] == '/' || (target[0] && target[1] == ':');
    char *joined = NULL;
    const char *probe8 = target;
    if (!absolute) {
        size_t dir_len = strlen(linkpath);
        while (dir_len > 0 && linkpath[dir_len - 1] != '\\' && linkpath[dir_len - 1] != '/' && linkpath[dir_len - 1] != ':') --dir_len;
        size_t t_len = strlen(target);
        joined = (char *)HeapAlloc(GetProcessHeap(), 0, dir_len + t_len + 1);
        if (!joined) {
            HeapFree(GetProcessHeap(), 0, wtarget);
            HeapFree(GetProcessHeap(), 0, wlink);
            return PROVEN_SYS_FS_OPEN_ERROR;
        }
        memcpy(joined, linkpath, dir_len);
        memcpy(joined + dir_len, target, t_len + 1);
        probe8 = joined;
    }
    wchar_t *probe = utf8_to_wide_alloc(probe8);
    DWORD attrs = probe ? GetFileAttributesW(probe) : INVALID_FILE_ATTRIBUTES;
    if (probe) HeapFree(GetProcessHeap(), 0, probe);
    DWORD flags = (attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY))
                      ? SYMBOLIC_LINK_FLAG_DIRECTORY : 0;

    /* ALLOW_UNPRIVILEGED_CREATE lets Developer Mode create links without elevation. Windows
     * before 10 1703 rejects the flag itself as an invalid parameter; retry without it. */
    bool ok = CreateSymbolicLinkW(wlink, wtarget, flags | SYMBOLIC_LINK_FLAG_ALLOW_UNPRIVILEGED_CREATE) != 0;
    DWORD e = ok ? 0 : GetLastError();
    if (!ok && e == ERROR_INVALID_PARAMETER) {
        ok = CreateSymbolicLinkW(wlink, wtarget, flags) != 0;
        e = ok ? 0 : GetLastError();
    }
    if (joined) HeapFree(GetProcessHeap(), 0, joined);
    HeapFree(GetProcessHeap(), 0, wtarget);
    HeapFree(GetProcessHeap(), 0, wlink);
    if (ok) return PROVEN_SYS_FS_OPEN_OK;
    SetLastError(e);
    if (e == ERROR_PRIVILEGE_NOT_HELD || e == ERROR_ACCESS_DENIED) return PROVEN_SYS_FS_OPEN_DENIED;
    if (e == ERROR_PATH_NOT_FOUND) return PROVEN_SYS_FS_OPEN_NOT_FOUND;
    return PROVEN_SYS_FS_OPEN_ERROR;
#else
    if (symlink(target, linkpath) == 0) return PROVEN_SYS_FS_OPEN_OK;
    if (errno == ENOENT || errno == ENOTDIR) return PROVEN_SYS_FS_OPEN_NOT_FOUND;
    if (errno == EACCES || errno == EPERM || errno == EROFS) return PROVEN_SYS_FS_OPEN_DENIED;
    return PROVEN_SYS_FS_OPEN_ERROR;
#endif
}

bool proven_sys_fs_symlink(const char *target, const char *linkpath) {
    return proven_sys_fs_symlink_checked(target, linkpath) == PROVEN_SYS_FS_OPEN_OK;
}

#if !defined(_WIN32) && !defined(_WIN64)
#include <sys/mman.h>
#endif

proven_sys_mmap_res_t proven_sys_fs_create(proven_sys_file_handle_t handle, size_t offset, size_t size, int prot, int flags) {
    proven_sys_mmap_res_t res = { .ptr = NULL, .internal_handle = NULL };
#if defined(_WIN32) || defined(_WIN64)
    if (!handle.handle) return res;
    HANDLE hFile = (HANDLE)handle.handle;
    DWORD flProtect = 0;
    DWORD dwAccess = 0;

    if (prot & 0x02) { // Write
        flProtect = PAGE_READWRITE;
        dwAccess = FILE_MAP_WRITE;
    } else {
        flProtect = PAGE_READONLY;
        dwAccess = FILE_MAP_READ;
    }

    if (flags & 0x01) { // Private (Copy on write)
        flProtect = PAGE_WRITECOPY;
        dwAccess = FILE_MAP_COPY;
    }

    // Windows requires a separate Mapping object
    HANDLE hMap = CreateFileMappingW(hFile, NULL, flProtect, 0, 0, NULL);
    if (!hMap) return res;

    uint64_t map_offset = (uint64_t)offset;
    void *ptr = MapViewOfFile(hMap, dwAccess,
                              (DWORD)(map_offset >> 32),
                              (DWORD)(map_offset & UINT64_C(0xFFFFFFFF)),
                              size);
    if (!ptr) {
        CloseHandle(hMap);
        return res;
    }

    res.ptr = ptr;
    res.internal_handle = (void*)hMap;
    return res;
#else
    if (handle.fd < 0) return res;
    int fd = handle.fd;
    int p = 0;
    if (prot & 0x01) p |= PROT_READ;
    if (prot & 0x02) p |= PROT_WRITE;
    if (prot & 0x04) p |= PROT_EXEC;

    int f = 0;
    if (flags & 0x01) f |= MAP_PRIVATE;
    if (flags & 0x02) f |= MAP_SHARED;

    off_t mmap_offset = (off_t)offset;
    if ((size_t)mmap_offset != offset) return res;

    void *ptr = mmap(NULL, size, p, f, fd, mmap_offset);
    if (ptr == MAP_FAILED) return res;

    res.ptr = ptr;
    return res;
#endif
}

size_t proven_sys_fs_mmap_offset_granularity(void) {
#if defined(_WIN32) || defined(_WIN64)
    SYSTEM_INFO info;
    GetSystemInfo(&info);
    return (size_t)info.dwAllocationGranularity;
#else
    long page_size = sysconf(_SC_PAGESIZE);
    if (page_size <= 0) {
        page_size = 4096;
    }
    return (size_t)page_size;
#endif
}

bool proven_sys_fs_destroy(void *ptr, size_t size, void *internal_handle) {
#if defined(_WIN32) || defined(_WIN64)
    (void)size;
    UnmapViewOfFile(ptr);
    if (internal_handle) CloseHandle((HANDLE)internal_handle);
    return true;
#else
    (void)internal_handle;
    return munmap(ptr, size) == 0;
#endif
}

bool proven_sys_fs_sync(void *ptr, size_t size) {
#if defined(_WIN32) || defined(_WIN64)
    return FlushViewOfFile(ptr, size) != 0;
#else
    return msync(ptr, size, MS_SYNC) == 0;
#endif
}

/* ===========================================================================================
 * A directory handle and calls under it (RFC-0070 P1). POSIX: the *at calls with O_NOFOLLOW; a
 * refusal is then classified by looking at the name without following it, because the errno a
 * system gives for "a link was there" differs (ELOOP, EMLINK, ENOTDIR with O_DIRECTORY).
 * =========================================================================================== */
#if !defined(_WIN32) && !defined(_WIN64)

#define DIRH_NONE ((proven_sys_dirh_t){ .fd = -1 })

/* What `name` of `dfd` is, not following it: 'l' a link, 'd' a directory, 'o' anything else, 0 nothing
 * (or it could not be told). */
static char posix_kind_at(int dfd, const char *name) {
    struct stat st;
    if (fstatat(dfd, name, &st, AT_SYMLINK_NOFOLLOW) != 0) return 0;
    return S_ISLNK(st.st_mode) ? 'l' : S_ISDIR(st.st_mode) ? 'd' : 'o';
}

bool proven_sys_fs_dirh_valid(proven_sys_dirh_t dir) { return dir.fd > 0; }

/* Never fd 0 for a directory handle: fs.c reads a zeroed handle as "none". A program that closed stdin
 * gets 0 from the next open, so that one is moved up. */
static proven_sys_dirh_t posix_dirh(int fd) {
    if (fd == 0) {
        int moved = fcntl(fd, F_DUPFD_CLOEXEC, 1);
        (void)close(fd);
        fd = moved;
    }
    return (proven_sys_dirh_t){ .fd = fd };
}

proven_sys_dirh_t proven_sys_fs_dirh_open(const char *path, proven_sys_fs_open_result_t *reason) {
    int fd = open(path, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (fd >= 0) {
        proven_sys_dirh_t h = posix_dirh(fd);
        *reason = h.fd > 0 ? PROVEN_SYS_FS_OPEN_OK : PROVEN_SYS_FS_OPEN_ERROR;
        return h;
    }
    int e = errno;
    struct stat st;
    /* ENOTDIR is both "a component on the way is not a directory" and "the last one is not": ask. */
    if (e == ENOTDIR && stat(path, &st) == 0 && !S_ISDIR(st.st_mode)) *reason = PROVEN_SYS_FS_OPEN_NOT_DIR;
    else *reason = open_reason(e);
    return DIRH_NONE;
}

proven_sys_dirh_t proven_sys_fs_dirh_open_at(proven_sys_dirh_t dir, const char *name, proven_sys_fs_open_result_t *reason) {
    int fd = openat(dir.fd, name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (fd >= 0) {
        proven_sys_dirh_t h = posix_dirh(fd);
        *reason = h.fd > 0 ? PROVEN_SYS_FS_OPEN_OK : PROVEN_SYS_FS_OPEN_ERROR;
        return h;
    }
    int e = errno;
    char k = posix_kind_at(dir.fd, name);
    *reason = k == 'l' ? PROVEN_SYS_FS_OPEN_IS_LINK : k == 'o' ? PROVEN_SYS_FS_OPEN_NOT_DIR : open_reason(e);
    return DIRH_NONE;
}

void proven_sys_fs_dirh_close(proven_sys_dirh_t dir) {
    if (dir.fd >= 0) (void)close(dir.fd);
}

proven_sys_file_handle_t proven_sys_fs_open_at(proven_sys_dirh_t dir, const char *name, int flags,
                                               proven_sys_fs_open_result_t *reason) {
    const bool wants_read = (flags & PROVEN_SYS_FS_READ) != 0;
    const bool wants_write = (flags & (PROVEN_SYS_FS_WRITE | PROVEN_SYS_FS_APPEND)) != 0;
    int o = (wants_read && wants_write) ? O_RDWR : wants_write ? O_WRONLY : O_RDONLY;
    if (flags & PROVEN_SYS_FS_APPEND) o |= O_APPEND;
    if (flags & PROVEN_SYS_FS_CREATE_NEW) o |= O_CREAT | O_EXCL;
    else if (flags & PROVEN_SYS_FS_CREATE) o |= O_CREAT;
    /* O_NOFOLLOW refuses a link at `name` before O_TRUNC can touch anything. */
    if (flags & PROVEN_SYS_FS_TRUNC) o |= O_TRUNC;
    int fd = openat(dir.fd, name, o | O_NOFOLLOW | O_CLOEXEC, (flags & (PROVEN_SYS_FS_PRIVATE | PROVEN_SYS_FS_OWNER_ONLY)) ? 0600 : 0666);
    if (fd < 0) {
        int e = errno;
        char k = posix_kind_at(dir.fd, name);
        *reason = k == 'l' ? PROVEN_SYS_FS_OPEN_IS_LINK
                : (e == EISDIR || k == 'd') ? PROVEN_SYS_FS_OPEN_IS_DIR : open_reason(e);
        return (proven_sys_file_handle_t){ .fd = -1 };
    }
    struct stat st;
    const bool known = fstat(fd, &st) == 0;
    if (!known || S_ISDIR(st.st_mode)) {   /* a read-only open of a directory succeeds */
        int e = errno;
        (void)close(fd);
        *reason = known ? PROVEN_SYS_FS_OPEN_IS_DIR : open_reason(e);
        return (proven_sys_file_handle_t){ .fd = -1 };
    }
    *reason = PROVEN_SYS_FS_OPEN_OK;
    return (proven_sys_file_handle_t){ .fd = fd };
}

proven_sys_fs_open_result_t proven_sys_fs_mkdir_at(proven_sys_dirh_t dir, const char *name, bool owner_only) {
    if (mkdirat(dir.fd, name, owner_only ? 0700 : 0777) == 0) return PROVEN_SYS_FS_OPEN_OK;
    int e = errno;
    if (e == EEXIST && posix_kind_at(dir.fd, name) == 'l') return PROVEN_SYS_FS_OPEN_IS_LINK;
    return path_refusal(e);
}

proven_sys_fs_open_result_t proven_sys_fs_remove_at(proven_sys_dirh_t dir, const char *name, bool is_dir) {
    if (unlinkat(dir.fd, name, is_dir ? AT_REMOVEDIR : 0) == 0) return PROVEN_SYS_FS_OPEN_OK;
    int e = errno;
    char k = posix_kind_at(dir.fd, name);
    if (!is_dir && k == 'd') return PROVEN_SYS_FS_OPEN_IS_DIR;          /* EISDIR, or EPERM on some */
    if (is_dir && (k == 'l' || k == 'o')) return PROVEN_SYS_FS_OPEN_NOT_DIR;
    if (e == EEXIST || e == ENOTEMPTY) return PROVEN_SYS_FS_OPEN_NOT_EMPTY;  /* POSIX allows either */
    return path_refusal(e);
}

proven_sys_fs_open_result_t proven_sys_fs_rename_at(proven_sys_dirh_t from, const char *from_name,
                                                    proven_sys_dirh_t to, const char *to_name, bool replace) {
    int r;
    if (replace) {
        r = renameat(from.fd, from_name, to.fd, to_name);
    } else {
#if defined(__linux__) && defined(SYS_renameat2)
        r = (int)syscall(SYS_renameat2, from.fd, from_name, to.fd, to_name, 1u /* RENAME_NOREPLACE */);
        if (r != 0 && (errno == EINVAL || errno == ENOSYS)) return PROVEN_SYS_FS_OPEN_UNSUPPORTED;
#elif defined(__APPLE__) && defined(RENAME_EXCL)
        r = renameatx_np(from.fd, from_name, to.fd, to_name, RENAME_EXCL);
        if (r != 0 && (errno == ENOTSUP || errno == EINVAL)) return PROVEN_SYS_FS_OPEN_UNSUPPORTED;
#else
        /* No system call that refuses a taken name in the same step: checking first and renaming
         * after would be the race this API exists to close. */
        return PROVEN_SYS_FS_OPEN_UNSUPPORTED;
#endif
    }
    if (r == 0) return PROVEN_SYS_FS_OPEN_OK;
    int e = errno;
    if (e == EEXIST) return replace ? PROVEN_SYS_FS_OPEN_NOT_EMPTY : PROVEN_SYS_FS_OPEN_EXISTS;
    if (e == ENOTEMPTY) return PROVEN_SYS_FS_OPEN_NOT_EMPTY;
    if (e == EISDIR) return PROVEN_SYS_FS_OPEN_IS_DIR;
    if (e == ENOTDIR && posix_kind_at(from.fd, from_name) != 0) return PROVEN_SYS_FS_OPEN_NOT_DIR;
    return path_refusal(e);
}

proven_sys_fs_stat_result_t proven_sys_fs_stat_at(proven_sys_dirh_t dir, const char *name, proven_sys_fs_stat_t *out) {
    struct stat st;
    if (fstatat(dir.fd, name, &st, AT_SYMLINK_NOFOLLOW) != 0)
        return (errno == ENOENT || errno == ENOTDIR) ? PROVEN_SYS_FS_STAT_NOT_FOUND : PROVEN_SYS_FS_STAT_ERROR;
    return posix_fill_stat(&st, out) ? PROVEN_SYS_FS_STAT_OK : PROVEN_SYS_FS_STAT_ERROR;
}

bool proven_sys_fs_fstat(proven_sys_file_handle_t file, proven_sys_fs_stat_t *out) {
    struct stat st;
    return file.fd >= 0 && fstat(file.fd, &st) == 0 && posix_fill_stat(&st, out);
}

bool proven_sys_fs_dirh_stat(proven_sys_dirh_t dir, proven_sys_fs_stat_t *out) {
    struct stat st;
    return dir.fd >= 0 && fstat(dir.fd, &st) == 0 && posix_fill_stat(&st, out);
}

static void posix_times(struct timespec ts[2], long long as, unsigned int ans, long long ms, unsigned int mns) {
    ts[0].tv_sec = (time_t)as;
    ts[0].tv_nsec = ans == PROVEN_SYS_FS_TIME_KEEP ? UTIME_OMIT : (long)ans;
    ts[1].tv_sec = (time_t)ms;
    ts[1].tv_nsec = mns == PROVEN_SYS_FS_TIME_KEEP ? UTIME_OMIT : (long)mns;
}

proven_sys_fs_open_result_t proven_sys_fs_set_times(proven_sys_file_handle_t file, long long atime, unsigned int atime_ns,
                                                    long long mtime, unsigned int mtime_ns) {
    struct timespec ts[2];
    posix_times(ts, atime, atime_ns, mtime, mtime_ns);
    return futimens(file.fd, ts) == 0 ? PROVEN_SYS_FS_OPEN_OK : path_refusal(errno);
}

proven_sys_fs_open_result_t proven_sys_fs_set_times_at(proven_sys_dirh_t dir, const char *name, long long atime,
                                                       unsigned int atime_ns, long long mtime, unsigned int mtime_ns) {
    struct timespec ts[2];
    posix_times(ts, atime, atime_ns, mtime, mtime_ns);
    return utimensat(dir.fd, name, ts, AT_SYMLINK_NOFOLLOW) == 0 ? PROVEN_SYS_FS_OPEN_OK : path_refusal(errno);
}

proven_sys_dir_handle_t proven_sys_fs_dir_open_dirh(proven_sys_dirh_t dir) {
    /* Not dup(): a duplicate shares the directory's read position, so a second listing would start
     * where the first stopped. "." opened again is a description of its own. */
    int fd = openat(dir.fd, ".", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (fd < 0) return (proven_sys_dir_handle_t){ .internal = NULL };
    DIR *d = fdopendir(fd);
    if (!d) { (void)close(fd); return (proven_sys_dir_handle_t){ .internal = NULL }; }
    return posix_dir_wrap(d);
}

size_t proven_sys_fs_final_name(proven_sys_file_handle_t file, char *out, size_t cap, bool *unsupported) {
    *unsupported = false;
    if (file.fd < 0) return 0;
#if defined(__linux__)
    char link[64];
    (void)snprintf(link, sizeof link, "/proc/self/fd/%d", file.fd);
    /* readlink does not say how long the name is when it does not fit: give it room and ask again. */
    char buf[4096];
    ssize_t n = readlink(link, buf, sizeof buf);
    if (n <= 0) return 0;
    if ((size_t)n >= sizeof buf) {
        for (size_t room = sizeof buf * 2; room <= ((size_t)1 << 20); room *= 2) {
            char *big = malloc(room);
            if (!big) return 0;
            n = readlink(link, big, room);
            if (n > 0 && (size_t)n < room) {
                if ((size_t)n <= cap) memcpy(out, big, (size_t)n);
                free(big);
                return (size_t)n;
            }
            free(big);
            if (n <= 0) return 0;
        }
        return 0;
    }
    if ((size_t)n <= cap) memcpy(out, buf, (size_t)n);
    return (size_t)n;
#elif defined(__APPLE__) && defined(F_GETPATH)
    char buf[PATH_MAX];
    if (fcntl(file.fd, F_GETPATH, buf) == -1) return 0;
    size_t n = strlen(buf);
    if (n <= cap) memcpy(out, buf, n);
    return n;
#else
    (void)out; (void)cap;
    *unsupported = true;
    return 0;
#endif
}

#else /* Windows */

/*
 * Windows. The calls under a handle are ntdll's NtCreateFile (RootDirectory: the handle; the name: one
 * component) and NtSetInformationFile, found at run time - ntdll is mapped into every process, and a
 * program linking this library then links nothing new. Every open says FILE_OPEN_REPARSE_POINT, so a
 * reparse point (a symlink, a junction, any other) is opened as itself and refused when it is one.
 *
 * Measured on Windows 11, x86-64 and i686 (RFC-0070 probe, 2026-12-10): a file opened this way works with
 * ReadFile, WriteFile and the positioned reads; FILE_OVERWRITE_IF with FILE_OPEN_REPARSE_POINT turns a
 * symlink into an empty regular file - so a truncating open opens without truncating, checks that the
 * name is no link, and truncates through the handle; FILE_CREATE over a link is a name collision; the
 * Ex rename and disposition classes work with a RootDirectory; an empty name relative to a directory is
 * a fresh handle on it (ReOpenFile refuses a directory); `nul` and `a.` are made as names under a root.
 */
typedef NTSTATUS (NTAPI *pv_NtCreateFile_t)(PHANDLE, ACCESS_MASK, POBJECT_ATTRIBUTES, PIO_STATUS_BLOCK, PLARGE_INTEGER,
                                            ULONG, ULONG, ULONG, ULONG, PVOID, ULONG);
typedef NTSTATUS (NTAPI *pv_NtSetInformationFile_t)(HANDLE, PIO_STATUS_BLOCK, PVOID, ULONG, ULONG);
typedef ULONG (NTAPI *pv_RtlNtStatusToDosError_t)(NTSTATUS);
static pv_NtCreateFile_t pv_NtCreateFile;
static pv_NtSetInformationFile_t pv_NtSetInformationFile;
static pv_RtlNtStatusToDosError_t pv_RtlNtStatusToDosError;
static INIT_ONCE pv_nt_once = INIT_ONCE_STATIC_INIT;

static BOOL CALLBACK pv_nt_load(PINIT_ONCE once, PVOID param, PVOID *ctx) {
    (void)once; (void)param; (void)ctx;
    HMODULE nt = GetModuleHandleW(L"ntdll.dll");
    if (!nt) return TRUE;
    pv_NtCreateFile = (pv_NtCreateFile_t)(void *)GetProcAddress(nt, "NtCreateFile");
    pv_NtSetInformationFile = (pv_NtSetInformationFile_t)(void *)GetProcAddress(nt, "NtSetInformationFile");
    pv_RtlNtStatusToDosError = (pv_RtlNtStatusToDosError_t)(void *)GetProcAddress(nt, "RtlNtStatusToDosError");
    return TRUE;
}
static bool pv_nt(void) {
    (void)InitOnceExecuteOnce(&pv_nt_once, pv_nt_load, NULL, NULL);
    return pv_NtCreateFile && pv_NtSetInformationFile && pv_RtlNtStatusToDosError;
}

#define PV_ST_COLLISION        ((NTSTATUS)0xC0000035L)
#define PV_ST_NAME_NOT_FOUND   ((NTSTATUS)0xC0000034L)
#define PV_ST_PATH_NOT_FOUND   ((NTSTATUS)0xC000003AL)
#define PV_ST_IS_A_DIRECTORY   ((NTSTATUS)0xC00000BAL)
#define PV_ST_NOT_A_DIRECTORY  ((NTSTATUS)0xC0000103L)
#define PV_ST_INVALID_PARAM    ((NTSTATUS)0xC000000DL)
#define PV_ST_NOT_SUPPORTED    ((NTSTATUS)0xC00000BBL)
#define PV_ST_INVALID_CLASS    ((NTSTATUS)0xC0000003L)
#define PV_FILE_OPEN           1u
#define PV_FILE_CREATE         2u
#define PV_FILE_OPEN_IF        3u
#define PV_DIRECTORY_FILE      0x00000001u
#define PV_SYNC_NONALERT       0x00000020u
#define PV_NON_DIRECTORY_FILE  0x00000040u
#define PV_OPEN_REPARSE_POINT  0x00200000u

static proven_sys_fs_open_result_t pv_reason(NTSTATUS st) {
    if (st == PV_ST_COLLISION) return PROVEN_SYS_FS_OPEN_EXISTS;
    if (st == PV_ST_NAME_NOT_FOUND || st == PV_ST_PATH_NOT_FOUND) return PROVEN_SYS_FS_OPEN_NOT_FOUND;
    if (st == PV_ST_IS_A_DIRECTORY) return PROVEN_SYS_FS_OPEN_IS_DIR;
    if (st == PV_ST_NOT_A_DIRECTORY) return PROVEN_SYS_FS_OPEN_NOT_DIR;
    const DWORD e = pv_RtlNtStatusToDosError(st);
    SetLastError(e);
    return path_refusal(e);   /* ACCESS_DENIED (a read-only file deleted), SHARING, DIR_NOT_EMPTY, NOT_SAME_DEVICE */
}

/* The name (checked by fs.c: one component, at most 1,023 bytes of UTF-8) as UTF-16 on the stack. */
typedef struct { wchar_t w[1024]; USHORT bytes; } pv_name_t;
static bool pv_name(const char *name, pv_name_t *out) {
    const int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, name, -1, out->w, 1024);
    if (n <= 0) return false;
    out->bytes = (USHORT)((n - 1) * (int)sizeof(wchar_t));
    return true;
}

/* NtCreateFile relative to `root`: share everything (as proven_fs_open), synchronous, a reparse point as
 * itself, the name compared without case as Win32 does. */
static HANDLE pv_open_sd(HANDLE root, const wchar_t *name, USHORT bytes, ACCESS_MASK access, ULONG disposition,
                         ULONG options, SECURITY_DESCRIPTOR *sd, NTSTATUS *status) {
    UNICODE_STRING us;
    us.Buffer = (PWSTR)name;
    us.Length = bytes;
    us.MaximumLength = bytes;
    OBJECT_ATTRIBUTES oa;
    InitializeObjectAttributes(&oa, &us, OBJ_CASE_INSENSITIVE, root, sd);
    IO_STATUS_BLOCK io;
    HANDLE h = NULL;
    *status = pv_NtCreateFile(&h, access | SYNCHRONIZE, &oa, &io, NULL, FILE_ATTRIBUTE_NORMAL,
                              FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, disposition,
                              options | PV_SYNC_NONALERT | PV_OPEN_REPARSE_POINT, NULL, 0);
    return *status >= 0 ? h : NULL;
}
static HANDLE pv_open(HANDLE root, const wchar_t *name, USHORT bytes, ACCESS_MASK access, ULONG disposition,
                      ULONG options, NTSTATUS *status) {
    return pv_open_sd(root, name, bytes, access, disposition, options, NULL, status);
}

static DWORD pv_attrs(HANDLE h) {
    FILE_ATTRIBUTE_TAG_INFO t;
    return GetFileInformationByHandleEx(h, FileAttributeTagInfo, &t, sizeof t) ? t.FileAttributes : INVALID_FILE_ATTRIBUTES;
}

/* What `name` of `dir` is, not following it: 'l' a link, 'd' a directory, 'o' anything else, 0 nothing. */
static char pv_kind_at(HANDLE dir, const pv_name_t *n) {
    NTSTATUS st;
    HANDLE h = pv_open(dir, n->w, n->bytes, FILE_READ_ATTRIBUTES, PV_FILE_OPEN, 0, &st);
    if (!h) return 0;
    const DWORD a = pv_attrs(h);
    CloseHandle(h);
    if (a == INVALID_FILE_ATTRIBUTES) return 0;
    return (a & FILE_ATTRIBUTE_REPARSE_POINT) ? 'l' : (a & FILE_ATTRIBUTE_DIRECTORY) ? 'd' : 'o';
}

/* FILE_RENAME_INFORMATION(_EX): a ULONG of flags (the older class: a BOOLEAN in its first byte), the
 * target's directory, the name. */
typedef struct { ULONG flags; HANDLE root; ULONG bytes; WCHAR name[1024]; } pv_rename_t;

/* FILETIME counts (100 ns since 1601) and seconds plus nanoseconds since 1970. */
static void pv_split(long long q, long long *sec, unsigned int *ns) {
    const long long d = q - 116444736000000000LL;
    long long s = d / 10000000LL, r = d % 10000000LL;
    if (r < 0) { r += 10000000LL; s -= 1; }
    *sec = s;
    *ns = (unsigned int)r * 100u;
}
static bool pv_join(long long sec, unsigned int ns, LARGE_INTEGER *out) {
    if (sec < -11644473600LL || sec > 910692730085LL) return false;   /* 1601 .. 30828 */
    out->QuadPart = (sec + 11644473600LL) * 10000000LL + (long long)(ns / 100u);
    return true;
}

/* An open handle's record: the path form, the _at form and the handle forms all answer through here. */
static bool pv_fill_stat(HANDLE h, proven_sys_fs_stat_t *out) {
    BY_HANDLE_FILE_INFORMATION info;
    FILE_BASIC_INFO basic;
    if (!GetFileInformationByHandle(h, &info) || !GetFileInformationByHandleEx(h, FileBasicInfo, &basic, sizeof basic)) return false;
    out->is_link = (info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
    out->is_dir = (info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
    out->is_regular = !out->is_dir && !out->is_link;
    /* A reparse point that is no link (dedup, a cloud placeholder) keeps its size, as before RFC-0070:
     * only a directory reads as 0. */
    if (out->is_dir) {
        out->size = 0;
    } else {
        const uint64_t sz = ((uint64_t)info.nFileSizeHigh << 32) | info.nFileSizeLow;
        if (sz > (uint64_t)PROVEN_SIZE_MAX) return false;
        out->size = (size_t)sz;
    }
    out->mode = out->is_dir ? 0755u : 0644u;
    if (info.dwFileAttributes & FILE_ATTRIBUTE_READONLY) out->mode &= (unsigned int)~0222u;
    pv_split(basic.LastWriteTime.QuadPart, &out->mtime, &out->mtime_ns);
    pv_split(basic.LastAccessTime.QuadPart, &out->atime, &out->atime_ns);
    pv_split(basic.ChangeTime.QuadPart, &out->ctime, &out->ctime_ns);
    out->dev = (unsigned long long)info.dwVolumeSerialNumber;
    out->ino = ((unsigned long long)info.nFileIndexHigh << 32) | (unsigned long long)info.nFileIndexLow;
    out->uid = 0;
    out->gid = 0;
    out->nlink = (unsigned long long)info.nNumberOfLinks;
    return true;
}

bool proven_sys_fs_dirh_valid(proven_sys_dirh_t dir) { return dir.handle != NULL; }

proven_sys_dirh_t proven_sys_fs_dirh_open(const char *path, proven_sys_fs_open_result_t *reason) {
    wchar_t *w = utf8_to_wide_alloc(path);
    if (!w) { *reason = PROVEN_SYS_FS_OPEN_ERROR; return (proven_sys_dirh_t){ 0 }; }
    HANDLE h = CreateFileW(w, FILE_LIST_DIRECTORY | FILE_TRAVERSE | FILE_READ_ATTRIBUTES | SYNCHRONIZE,
                           FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING,
                           FILE_FLAG_BACKUP_SEMANTICS, NULL);
    const DWORD e = h == INVALID_HANDLE_VALUE ? GetLastError() : 0;
    HeapFree(GetProcessHeap(), 0, w);
    if (h == INVALID_HANDLE_VALUE) { *reason = open_reason(e); return (proven_sys_dirh_t){ 0 }; }
    const DWORD a = pv_attrs(h);
    if (a == INVALID_FILE_ATTRIBUTES || !(a & FILE_ATTRIBUTE_DIRECTORY)) {   /* backup semantics opens a file too */
        CloseHandle(h);
        *reason = a == INVALID_FILE_ATTRIBUTES ? PROVEN_SYS_FS_OPEN_ERROR : PROVEN_SYS_FS_OPEN_NOT_DIR;
        return (proven_sys_dirh_t){ 0 };
    }
    *reason = PROVEN_SYS_FS_OPEN_OK;
    return (proven_sys_dirh_t){ .handle = h };
}

proven_sys_dirh_t proven_sys_fs_dirh_open_at(proven_sys_dirh_t dir, const char *name, proven_sys_fs_open_result_t *reason) {
    pv_name_t n;
    if (!pv_nt() || !pv_name(name, &n)) { *reason = PROVEN_SYS_FS_OPEN_ERROR; return (proven_sys_dirh_t){ 0 }; }
    NTSTATUS st;
    HANDLE h = pv_open((HANDLE)dir.handle, n.w, n.bytes, FILE_LIST_DIRECTORY | FILE_TRAVERSE | FILE_READ_ATTRIBUTES,
                       PV_FILE_OPEN, PV_DIRECTORY_FILE, &st);
    if (!h) {
        *reason = pv_kind_at((HANDLE)dir.handle, &n) == 'l' ? PROVEN_SYS_FS_OPEN_IS_LINK : pv_reason(st);
        return (proven_sys_dirh_t){ 0 };
    }
    const DWORD a = pv_attrs(h);
    if (a == INVALID_FILE_ATTRIBUTES || (a & FILE_ATTRIBUTE_REPARSE_POINT)) {
        CloseHandle(h);
        *reason = a == INVALID_FILE_ATTRIBUTES ? PROVEN_SYS_FS_OPEN_ERROR : PROVEN_SYS_FS_OPEN_IS_LINK;
        return (proven_sys_dirh_t){ 0 };
    }
    *reason = PROVEN_SYS_FS_OPEN_OK;
    return (proven_sys_dirh_t){ .handle = h };
}

void proven_sys_fs_dirh_close(proven_sys_dirh_t dir) {
    if (dir.handle) CloseHandle((HANDLE)dir.handle);
}

proven_sys_file_handle_t proven_sys_fs_open_at(proven_sys_dirh_t dir, const char *name, int flags,
                                               proven_sys_fs_open_result_t *reason) {
    pv_name_t n;
    if (!pv_nt() || !pv_name(name, &n)) { *reason = PROVEN_SYS_FS_OPEN_ERROR; return (proven_sys_file_handle_t){ 0 }; }
    ACCESS_MASK access = FILE_READ_ATTRIBUTES;
    if (flags & PROVEN_SYS_FS_READ) access |= GENERIC_READ;
    if (flags & PROVEN_SYS_FS_APPEND) access |= FILE_APPEND_DATA;
    else if (flags & (PROVEN_SYS_FS_WRITE | PROVEN_SYS_FS_TRUNC)) access |= GENERIC_WRITE;
    /* Never an overwriting disposition: it would replace a link at the name before it could be refused. */
    const ULONG disposition = (flags & PROVEN_SYS_FS_CREATE_NEW) ? PV_FILE_CREATE
                            : (flags & PROVEN_SYS_FS_CREATE) ? PV_FILE_OPEN_IF : PV_FILE_OPEN;
    pv_owner_only_t oo;
    SECURITY_DESCRIPTOR *sd = NULL;
    if ((flags & PROVEN_SYS_FS_OWNER_ONLY) && !(sd = pv_owner_only_sd(&oo, false))) {
        *reason = PROVEN_SYS_FS_OPEN_ERROR;
        return (proven_sys_file_handle_t){ 0 };
    }
    NTSTATUS st;
    HANDLE h = pv_open_sd((HANDLE)dir.handle, n.w, n.bytes, access, disposition, PV_NON_DIRECTORY_FILE, sd, &st);
    if (!h) {
        const char k = pv_kind_at((HANDLE)dir.handle, &n);
        *reason = k == 'l' ? PROVEN_SYS_FS_OPEN_IS_LINK : k == 'd' ? PROVEN_SYS_FS_OPEN_IS_DIR : pv_reason(st);
        return (proven_sys_file_handle_t){ 0 };
    }
    const DWORD a = pv_attrs(h);
    if (a == INVALID_FILE_ATTRIBUTES || (a & FILE_ATTRIBUTE_REPARSE_POINT)) {
        CloseHandle(h);
        *reason = a == INVALID_FILE_ATTRIBUTES ? PROVEN_SYS_FS_OPEN_ERROR : PROVEN_SYS_FS_OPEN_IS_LINK;
        return (proven_sys_file_handle_t){ 0 };
    }
    if (flags & PROVEN_SYS_FS_TRUNC) {
        FILE_END_OF_FILE_INFO eof;
        eof.EndOfFile.QuadPart = 0;
        if (!SetFileInformationByHandle(h, FileEndOfFileInfo, &eof, sizeof eof)) {
            const DWORD e = GetLastError();
            CloseHandle(h);
            *reason = open_reason(e);
            return (proven_sys_file_handle_t){ 0 };
        }
    }
    *reason = PROVEN_SYS_FS_OPEN_OK;
    return (proven_sys_file_handle_t){ .handle = h };
}

proven_sys_fs_open_result_t proven_sys_fs_mkdir_at(proven_sys_dirh_t dir, const char *name, bool owner_only) {
    pv_name_t n;
    if (!pv_nt() || !pv_name(name, &n)) return PROVEN_SYS_FS_OPEN_ERROR;
    pv_owner_only_t oo;
    SECURITY_DESCRIPTOR *sd = NULL;
    if (owner_only && !(sd = pv_owner_only_sd(&oo, true))) return PROVEN_SYS_FS_OPEN_ERROR;
    NTSTATUS st;
    HANDLE h = pv_open_sd((HANDLE)dir.handle, n.w, n.bytes, FILE_LIST_DIRECTORY, PV_FILE_CREATE, PV_DIRECTORY_FILE, sd, &st);
    if (h) { CloseHandle(h); return PROVEN_SYS_FS_OPEN_OK; }
    if (pv_kind_at((HANDLE)dir.handle, &n) == 'l') return PROVEN_SYS_FS_OPEN_IS_LINK;
    /* A name taken by a file answers "not a directory" with FILE_CREATE: it is taken all the same. */
    return st == PV_ST_IS_A_DIRECTORY || st == PV_ST_NOT_A_DIRECTORY ? PROVEN_SYS_FS_OPEN_EXISTS : pv_reason(st);
}

proven_sys_fs_open_result_t proven_sys_fs_remove_at(proven_sys_dirh_t dir, const char *name, bool is_dir) {
    pv_name_t n;
    if (!pv_nt() || !pv_name(name, &n)) return PROVEN_SYS_FS_OPEN_ERROR;
    NTSTATUS st;
    HANDLE h = pv_open((HANDLE)dir.handle, n.w, n.bytes, DELETE | FILE_READ_ATTRIBUTES, PV_FILE_OPEN, 0, &st);
    if (!h) return pv_reason(st);
    const DWORD a = pv_attrs(h);
    proven_sys_fs_open_result_t why = PROVEN_SYS_FS_OPEN_OK;
    if (a == INVALID_FILE_ATTRIBUTES) why = PROVEN_SYS_FS_OPEN_ERROR;
    else if (a & FILE_ATTRIBUTE_REPARSE_POINT) { if (is_dir) why = PROVEN_SYS_FS_OPEN_NOT_DIR; }   /* a link goes as a file */
    else if ((a & FILE_ATTRIBUTE_DIRECTORY) && !is_dir) why = PROVEN_SYS_FS_OPEN_IS_DIR;
    else if (!(a & FILE_ATTRIBUTE_DIRECTORY) && is_dir) why = PROVEN_SYS_FS_OPEN_NOT_DIR;
    if (why == PROVEN_SYS_FS_OPEN_OK) {
        IO_STATUS_BLOCK io;
        ULONG ex = 0x1u | 0x2u;   /* FILE_DISPOSITION_DELETE | FILE_DISPOSITION_POSIX_SEMANTICS */
        st = pv_NtSetInformationFile(h, &io, &ex, sizeof ex, 64 /* FileDispositionInformationEx */);
        if (st == PV_ST_INVALID_PARAM || st == PV_ST_NOT_SUPPORTED || st == PV_ST_INVALID_CLASS) {
            BOOLEAN del = TRUE;   /* older Windows, FAT: the name goes at the last close */
            st = pv_NtSetInformationFile(h, &io, &del, sizeof del, 13 /* FileDispositionInformation */);
        }
        if (st < 0) why = pv_reason(st);
    }
    CloseHandle(h);
    return why;
}

proven_sys_fs_open_result_t proven_sys_fs_rename_at(proven_sys_dirh_t from, const char *from_name,
                                                    proven_sys_dirh_t to, const char *to_name, bool replace) {
    pv_name_t f, t;
    if (!pv_nt() || !pv_name(from_name, &f) || !pv_name(to_name, &t)) return PROVEN_SYS_FS_OPEN_ERROR;
    NTSTATUS st;
    HANDLE h = pv_open((HANDLE)from.handle, f.w, f.bytes, DELETE | FILE_READ_ATTRIBUTES, PV_FILE_OPEN, 0, &st);
    if (!h) return pv_reason(st);
    pv_rename_t r;
    memset(&r, 0, sizeof r);
    r.flags = 0x2u | (replace ? 0x1u : 0u);   /* POSIX_SEMANTICS | REPLACE_IF_EXISTS */
    r.root = (HANDLE)to.handle;
    r.bytes = t.bytes;
    memcpy(r.name, t.w, t.bytes);
    /* The whole buffer, not offsetof(name) + bytes: the system wants at least the declared structure
     * (FileName[1], padded), so a one-character name sized exactly is STATUS_INFO_LENGTH_MISMATCH -
     * measured: "h" failed where "h2" did not. FileNameLength says how much of it is the name. */
    const ULONG size = (ULONG)sizeof r;
    IO_STATUS_BLOCK io;
    st = pv_NtSetInformationFile(h, &io, &r, size, 65 /* FileRenameInformationEx */);
    if (st == PV_ST_INVALID_PARAM || st == PV_ST_NOT_SUPPORTED || st == PV_ST_INVALID_CLASS) {
        r.flags = replace ? 1u : 0u;   /* the older class: ReplaceIfExists in the first byte */
        st = pv_NtSetInformationFile(h, &io, &r, size, 10 /* FileRenameInformation */);
    }
    CloseHandle(h);
    if (st >= 0) return PROVEN_SYS_FS_OPEN_OK;
    if (st == PV_ST_COLLISION) return replace ? PROVEN_SYS_FS_OPEN_DENIED : PROVEN_SYS_FS_OPEN_EXISTS;
    return pv_reason(st);
}

proven_sys_fs_stat_result_t proven_sys_fs_stat_at(proven_sys_dirh_t dir, const char *name, proven_sys_fs_stat_t *out) {
    pv_name_t n;
    if (!pv_nt() || !pv_name(name, &n)) return PROVEN_SYS_FS_STAT_ERROR;
    NTSTATUS st;
    HANDLE h = pv_open((HANDLE)dir.handle, n.w, n.bytes, FILE_READ_ATTRIBUTES, PV_FILE_OPEN, 0, &st);
    if (!h) return (st == PV_ST_NAME_NOT_FOUND || st == PV_ST_PATH_NOT_FOUND) ? PROVEN_SYS_FS_STAT_NOT_FOUND : PROVEN_SYS_FS_STAT_ERROR;
    const bool ok = pv_fill_stat(h, out);
    CloseHandle(h);
    return ok ? PROVEN_SYS_FS_STAT_OK : PROVEN_SYS_FS_STAT_ERROR;
}

bool proven_sys_fs_fstat(proven_sys_file_handle_t file, proven_sys_fs_stat_t *out) {
    return file.handle && pv_fill_stat((HANDLE)file.handle, out);
}

bool proven_sys_fs_dirh_stat(proven_sys_dirh_t dir, proven_sys_fs_stat_t *out) {
    return dir.handle && pv_fill_stat((HANDLE)dir.handle, out);
}

/* Zero in a FILE_BASIC_INFO time means "leave it". */
static bool pv_times(FILE_BASIC_INFO *b, long long as, unsigned int ans, long long ms, unsigned int mns) {
    memset(b, 0, sizeof *b);
    if (ans != PROVEN_SYS_FS_TIME_KEEP && !pv_join(as, ans, &b->LastAccessTime)) return false;
    if (mns != PROVEN_SYS_FS_TIME_KEEP && !pv_join(ms, mns, &b->LastWriteTime)) return false;
    return true;
}

proven_sys_fs_open_result_t proven_sys_fs_set_times(proven_sys_file_handle_t file, long long atime, unsigned int atime_ns,
                                                    long long mtime, unsigned int mtime_ns) {
    FILE_BASIC_INFO b;
    if (!pv_times(&b, atime, atime_ns, mtime, mtime_ns)) return PROVEN_SYS_FS_OPEN_ERROR;
    if (SetFileInformationByHandle((HANDLE)file.handle, FileBasicInfo, &b, sizeof b)) return PROVEN_SYS_FS_OPEN_OK;
    DWORD e = GetLastError();
    if (e == ERROR_ACCESS_DENIED) {
        /* A file opened only to read may not write its attributes through that handle; POSIX lets its
         * owner set the times anyway. Ask for that one right on a handle of its own. */
        HANDLE w = ReOpenFile((HANDLE)file.handle, FILE_WRITE_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, 0);
        if (w != INVALID_HANDLE_VALUE) {
            const BOOL ok = SetFileInformationByHandle(w, FileBasicInfo, &b, sizeof b);
            e = ok ? 0 : GetLastError();
            CloseHandle(w);
            if (ok) return PROVEN_SYS_FS_OPEN_OK;
        }
    }
    return path_refusal(e);
}

proven_sys_fs_open_result_t proven_sys_fs_set_times_at(proven_sys_dirh_t dir, const char *name, long long atime,
                                                       unsigned int atime_ns, long long mtime, unsigned int mtime_ns) {
    pv_name_t n;
    FILE_BASIC_INFO b;
    if (!pv_nt() || !pv_name(name, &n) || !pv_times(&b, atime, atime_ns, mtime, mtime_ns)) return PROVEN_SYS_FS_OPEN_ERROR;
    NTSTATUS st;
    HANDLE h = pv_open((HANDLE)dir.handle, n.w, n.bytes, FILE_WRITE_ATTRIBUTES | FILE_READ_ATTRIBUTES, PV_FILE_OPEN, 0, &st);
    if (!h) return pv_reason(st);
    const BOOL ok = SetFileInformationByHandle(h, FileBasicInfo, &b, sizeof b);
    const DWORD e = ok ? 0 : GetLastError();
    CloseHandle(h);
    return ok ? PROVEN_SYS_FS_OPEN_OK : path_refusal(e);
}

proven_sys_dir_handle_t proven_sys_fs_dir_open_dirh(proven_sys_dirh_t dir) {
    if (!pv_nt()) return (proven_sys_dir_handle_t){ .internal = NULL };
    NTSTATUS st;
    /* The empty name relative to the directory: a handle of its own, so this listing has its own place. */
    HANDLE h = pv_open((HANDLE)dir.handle, L"", 0, FILE_LIST_DIRECTORY | FILE_READ_ATTRIBUTES | FILE_TRAVERSE,
                       PV_FILE_OPEN, PV_DIRECTORY_FILE, &st);
    if (!h) return (proven_sys_dir_handle_t){ .internal = NULL };
    return win_dir_from_handle(h);
}

size_t proven_sys_fs_final_name(proven_sys_file_handle_t file, char *out, size_t cap, bool *unsupported) {
    *unsupported = false;
    if (!file.handle) return 0;
    const DWORD need = GetFinalPathNameByHandleW((HANDLE)file.handle, NULL, 0, FILE_NAME_NORMALIZED | VOLUME_NAME_DOS);
    if (need == 0) return 0;
    wchar_t *w = HeapAlloc(GetProcessHeap(), 0, ((size_t)need + 1) * sizeof(wchar_t));
    if (!w) return 0;
    const DWORD got = GetFinalPathNameByHandleW((HANDLE)file.handle, w, need + 1, FILE_NAME_NORMALIZED | VOLUME_NAME_DOS);
    size_t result = 0;
    if (got > 0 && got <= need) {
        /* \\?\C:\x -> C:\x; \\?\UNC\server\share -> \\server\share */
        const wchar_t *v = w;
        int len = (int)got;
        if (len >= 8 && wcsncmp(w, L"\\\\?\\UNC\\", 8) == 0) { w[6] = L'\\'; v = w + 6; len -= 6; }
        else if (len >= 4 && wcsncmp(w, L"\\\\?\\", 4) == 0) { v = w + 4; len -= 4; }
        const int n = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, v, len, NULL, 0, NULL, NULL);
        if (n > 0) {
            result = (size_t)n;
            if (result <= cap && WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, v, len, out, n, NULL, NULL) != n) result = 0;
        }
    }
    HeapFree(GetProcessHeap(), 0, w);
    return result;
}

#endif
