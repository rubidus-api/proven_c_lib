/* SPDX-License-Identifier: MIT */
#if !defined(_WIN32) && !defined(_WIN64)
#if (defined(__linux__) || defined(__APPLE__)) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE   /* pipe2, posix_spawn_file_actions_addchdir_np and _addclosefrom_np */
#endif
#if defined(__SIZEOF_POINTER__) && __SIZEOF_POINTER__ < 8 && !defined(_FILE_OFFSET_BITS)
#define _FILE_OFFSET_BITS 64           /* off_t of 64 bits on 32-bit systems too */
#endif
#ifndef _DEFAULT_SOURCE
#define _DEFAULT_SOURCE
#endif
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#endif

/*
 * proven_proc's system calls (RFC-0080 sections 4 to 6 and 10). POSIX: posix_spawn, pipes made
 * close-on-exec atomically, poll, waitid with WNOWAIT. Windows: CreateProcessW with an explicit
 * handle list, named pipes with overlapped I/O into buffers this object owns, a job for the tree.
 */
#include "proven_sys_proc.h"
#include "proven/utf.h"

#ifndef PROVEN_FREESTANDING

#include <stdalign.h>
#include <stddef.h>
#include <string.h>

static void *sp_alloc(proven_allocator_t a, size_t n) {
    proven_result_mem_mut_t r = a.alloc_fn(a.ctx, n ? n : 1, alignof(max_align_t));
    return r.err == PROVEN_OK ? r.value.ptr : NULL;
}

static void sp_free(proven_allocator_t a, void *p) {
    if (p) a.free_fn(a.ctx, p);
}

#define SP_DONT_WAIT ((proven_time_t)INT64_MIN)
#define SP_NO_DEADLINE ((proven_time_t)INT64_MAX)

/* Milliseconds to `until`, rounded up: -1 for none, 0 when it has passed. */
static long long sp_ms_left(proven_time_t until) {
    if (until == SP_NO_DEADLINE) return -1;
    if (until == SP_DONT_WAIT) return 0;
    const proven_time_t now = proven_time_monotonic_now();
    if (until <= now) return 0;
    const proven_time_t left = until - now;
    const long long ms = (long long)((left + 999999) / 1000000);
    return ms > 0x7FFFFFF0LL ? 0x7FFFFFF0LL : ms;
}

#if defined(_WIN32) || defined(_WIN64)
/* ============================================================================
 * Windows
 * ========================================================================== */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#define SP_BUF 4096

typedef struct {
    HANDLE h;          /* our end, overlapped; NULL when there is none or it ended */
    OVERLAPPED ov;
    BYTE buf[SP_BUF];
    DWORD have, at;
    bool pending, eof;
} sp_reader_t;

struct proven_sys_proc {
    HANDLE process, job;
    DWORD pid;
    HANDLE in_h;
    OVERLAPPED in_ov;
    BYTE in_buf[SP_BUF];
    bool in_pending;
    sp_reader_t out, err;
    bool new_group, ended;
    int code;
};

static wchar_t *sp_wide(proven_allocator_t a, const char *s, proven_err_t *err) {
    *err = PROVEN_ERR_INVALID_ARG;
    const int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s, -1, NULL, 0);
    if (n <= 0) return NULL;
    wchar_t *w = sp_alloc(a, (size_t)n * sizeof(wchar_t));
    if (!w) {
        *err = PROVEN_ERR_NOMEM;
        return NULL;
    }
    if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s, -1, w, n) <= 0) {
        sp_free(a, w);
        return NULL;
    }
    return w;
}

static DWORD sp_win_ms(proven_time_t until) {
    const long long ms = sp_ms_left(until);
    return ms < 0 ? INFINITE : (DWORD)ms;
}

static proven_err_t sp_err_from(DWORD e) {
    switch (e) {
    case ERROR_FILE_NOT_FOUND:
    case ERROR_PATH_NOT_FOUND:
    case ERROR_DIRECTORY:
    case ERROR_INVALID_NAME: return PROVEN_ERR_NOT_FOUND;
    case ERROR_ACCESS_DENIED: return PROVEN_ERR_PERMISSION;
    case ERROR_NOT_ENOUGH_MEMORY:
    case ERROR_OUTOFMEMORY: return PROVEN_ERR_NOMEM;
    case ERROR_BAD_EXE_FORMAT:
    case ERROR_FILENAME_EXCED_RANGE: return PROVEN_ERR_INVALID_ARG;
    default: return PROVEN_ERR_IO;
    }
}

static void sp_hex(wchar_t *dst, size_t *at, unsigned long long v) {
    static const char digits[] = "0123456789abcdef";
    for (int i = 15; i >= 0; --i) dst[(*at)++] = (wchar_t)digits[(v >> (i * 4)) & 0xF];
}

/* A pipe: our end (overlapped, not inheritable) and the child's (inheritable, synchronous).
 * `inbound`: the child writes and we read. */
static proven_err_t sp_pipe(void *salt, bool inbound, HANDLE *ours, HANDLE *theirs) {
    *ours = *theirs = NULL;
    for (unsigned attempt = 0; attempt < 8; ++attempt) {
        wchar_t name[96];
        const wchar_t prefix[] = L"\\\\.\\pipe\\proven-proc-";
        size_t at = 0;
        for (size_t i = 0; prefix[i]; ++i) name[at++] = prefix[i];
        LARGE_INTEGER qpc;
        QueryPerformanceCounter(&qpc);
        sp_hex(name, &at, (unsigned long long)GetCurrentProcessId());
        name[at++] = L'-';
        sp_hex(name, &at, (unsigned long long)qpc.QuadPart);
        name[at++] = L'-';
        sp_hex(name, &at, (unsigned long long)(uintptr_t)salt ^ ((unsigned long long)attempt << 56) ^ (inbound ? 1ull : 0ull));
        name[at] = 0;
        HANDLE h = CreateNamedPipeW(name, (inbound ? PIPE_ACCESS_INBOUND : PIPE_ACCESS_OUTBOUND) | FILE_FLAG_OVERLAPPED | FILE_FLAG_FIRST_PIPE_INSTANCE,
                                    PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS, 1, 65536, 65536, 0, NULL);
        if (h == INVALID_HANDLE_VALUE) {
            const DWORD e = GetLastError();
            if (e == ERROR_ACCESS_DENIED || e == ERROR_PIPE_BUSY) continue;   /* the name is taken */
            return sp_err_from(e);
        }
        SECURITY_ATTRIBUTES sa = { sizeof sa, NULL, TRUE };
        HANDLE c = CreateFileW(name, inbound ? GENERIC_WRITE : GENERIC_READ, 0, &sa, OPEN_EXISTING, 0, NULL);
        if (c == INVALID_HANDLE_VALUE) {
            const DWORD e = GetLastError();
            CloseHandle(h);
            return sp_err_from(e);
        }
        *ours = h;
        *theirs = c;
        return PROVEN_OK;
    }
    return PROVEN_ERR_IO;
}

static HANDLE sp_null(void) {
    SECURITY_ATTRIBUTES sa = { sizeof sa, NULL, TRUE };
    HANDLE h = CreateFileW(L"NUL", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, NULL);
    return h == INVALID_HANDLE_VALUE ? NULL : h;
}

static HANDLE sp_inherit(DWORD which) {
    HANDLE h = GetStdHandle(which), d = NULL;
    if (h == NULL || h == INVALID_HANDLE_VALUE) return NULL;
    if (!DuplicateHandle(GetCurrentProcess(), h, GetCurrentProcess(), &d, 0, TRUE, DUPLICATE_SAME_ACCESS)) return NULL;
    return d;
}

static void sp_close(HANDLE *h) {
    if (*h && *h != INVALID_HANDLE_VALUE) CloseHandle(*h);
    *h = NULL;
}

/* The environment block: each entry, NUL, and a final NUL. */
static wchar_t *sp_env_block(proven_allocator_t a, const char *const *envp, size_t n) {
    size_t units = 1;
    for (size_t i = 0; i < n; ++i) {
        const int k = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, envp[i], -1, NULL, 0);
        if (k <= 0) return NULL;
        units += (size_t)k;
    }
    if (n == 0) ++units;
    wchar_t *b = sp_alloc(a, units * sizeof(wchar_t));
    if (!b) return NULL;
    size_t at = 0;
    for (size_t i = 0; i < n; ++i) {
        const int k = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, envp[i], -1, b + at, (int)(units - at));
        if (k <= 0) { sp_free(a, b); return NULL; }
        at += (size_t)k;
    }
    if (n == 0) b[at++] = 0;
    b[at] = 0;
    return b;
}

proven_err_t proven_sys_proc_spawn(proven_allocator_t alloc, const proven_sys_proc_start_t *st, proven_sys_proc_t **out) {
    *out = NULL;
    proven_sys_proc_t *p = sp_alloc(alloc, sizeof *p);
    if (!p) return PROVEN_ERR_NOMEM;
    memset(p, 0, sizeof *p);
    HANDLE child[3] = { NULL, NULL, NULL };
    HANDLE null_h = NULL;
    wchar_t *app = NULL, *line = NULL, *cwd = NULL, *envb = NULL;
    LPPROC_THREAD_ATTRIBUTE_LIST attrs = NULL;
    bool attrs_init = false;
    PROCESS_INFORMATION pi = { 0 };
    proven_err_t e = PROVEN_OK;

    p->new_group = st->new_group;
    /* stdin */
    if (st->in == PROVEN_SYS_PROC_PIPE) e = sp_pipe(p, false, &p->in_h, &child[0]);
    else if (st->in == PROVEN_SYS_PROC_INHERIT) child[0] = sp_inherit(STD_INPUT_HANDLE);
    if (e != PROVEN_OK) goto fail;
    if (st->out == PROVEN_SYS_PROC_PIPE) e = sp_pipe(p, true, &p->out.h, &child[1]);
    else if (st->out == PROVEN_SYS_PROC_INHERIT) child[1] = sp_inherit(STD_OUTPUT_HANDLE);
    if (e != PROVEN_OK) goto fail;
    if (st->err == PROVEN_SYS_PROC_PIPE) e = sp_pipe((char *)p + 1, true, &p->err.h, &child[2]);
    else if (st->err == PROVEN_SYS_PROC_INHERIT) child[2] = sp_inherit(STD_ERROR_HANDLE);
    if (e != PROVEN_OK) goto fail;
    if (!child[0] || !child[1] || (!child[2] && st->err != PROVEN_SYS_PROC_MERGE_OUT)) {
        null_h = sp_null();
        if (!null_h) { e = sp_err_from(GetLastError()); goto fail; }
        for (int i = 0; i < 3; ++i) if (!child[i] && !(i == 2 && st->err == PROVEN_SYS_PROC_MERGE_OUT)) child[i] = null_h;
    }
    HANDLE child_err = st->err == PROVEN_SYS_PROC_MERGE_OUT ? child[1] : child[2];

    /* Exactly these, once each. */
    HANDLE list[3];
    DWORD count = 0;
    const HANDLE cand[3] = { child[0], child[1], child_err };
    for (int i = 0; i < 3; ++i) {
        bool seen = false;
        for (DWORD k = 0; k < count; ++k) if (list[k] == cand[i]) seen = true;
        if (!seen) list[count++] = cand[i];
    }
    SIZE_T asize = 0;
    (void)InitializeProcThreadAttributeList(NULL, 1, 0, &asize);
    attrs = sp_alloc(alloc, asize);
    if (!attrs) { e = PROVEN_ERR_NOMEM; goto fail; }
    if (!InitializeProcThreadAttributeList(attrs, 1, 0, &asize)) { e = sp_err_from(GetLastError()); goto fail; }
    attrs_init = true;
    if (!UpdateProcThreadAttribute(attrs, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, list, count * sizeof(HANDLE), NULL, NULL)) {
        e = sp_err_from(GetLastError());
        goto fail;
    }

    app = sp_wide(alloc, st->program, &e);
    if (!app) goto fail;
    line = sp_wide(alloc, st->command_line, &e);
    if (!line) goto fail;
    if (st->cwd) {
        cwd = sp_wide(alloc, st->cwd, &e);
        if (!cwd) goto fail;
    }
    if (st->envp) {
        envb = sp_env_block(alloc, st->envp, st->env_count);
        if (!envb) { e = PROVEN_ERR_NOMEM; goto fail; }
    }

    STARTUPINFOEXW si;
    memset(&si, 0, sizeof si);
    si.StartupInfo.cb = sizeof si;
    si.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    si.StartupInfo.hStdInput = child[0];
    si.StartupInfo.hStdOutput = child[1];
    si.StartupInfo.hStdError = child_err;
    si.lpAttributeList = attrs;
    DWORD flags = EXTENDED_STARTUPINFO_PRESENT | CREATE_UNICODE_ENVIRONMENT;
    /* With a console the child shares it, so Ctrl-C reaches it; without one, no window opens. */
    if (GetConsoleWindow() == NULL) flags |= CREATE_NO_WINDOW;
    if (st->new_group) flags |= CREATE_SUSPENDED;
    if (!CreateProcessW(app, line, NULL, NULL, TRUE, flags, envb, cwd, &si.StartupInfo, &pi)) {
        e = sp_err_from(GetLastError());
        goto fail;
    }
    if (st->new_group) {
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION lim;
        memset(&lim, 0, sizeof lim);
        lim.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        p->job = CreateJobObjectW(NULL, NULL);
        if (!p->job || !SetInformationJobObject(p->job, JobObjectExtendedLimitInformation, &lim, sizeof lim) ||
            !AssignProcessToJobObject(p->job, pi.hProcess)) {
            e = sp_err_from(GetLastError());
            TerminateProcess(pi.hProcess, 1);
            WaitForSingleObject(pi.hProcess, INFINITE);
            CloseHandle(pi.hThread);
            CloseHandle(pi.hProcess);
            goto fail;
        }
        ResumeThread(pi.hThread);
    }
    CloseHandle(pi.hThread);
    p->process = pi.hProcess;
    p->pid = pi.dwProcessId;
    p->in_ov.hEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
    p->out.ov.hEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
    p->err.ov.hEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (!p->in_ov.hEvent || !p->out.ov.hEvent || !p->err.ov.hEvent) {
        /* Started but cannot be watched: end it. */
        e = PROVEN_ERR_NOMEM;
        if (p->job) TerminateJobObject(p->job, 1);
        TerminateProcess(p->process, 1);
        WaitForSingleObject(p->process, INFINITE);
        goto fail;
    }
    if (!p->out.h) p->out.eof = true;
    if (!p->err.h) p->err.eof = true;
    for (int i = 0; i < 3; ++i) if (child[i] != null_h) sp_close(&child[i]);
    sp_close(&null_h);
    DeleteProcThreadAttributeList(attrs);
    sp_free(alloc, attrs);
    sp_free(alloc, app);
    sp_free(alloc, line);
    sp_free(alloc, cwd);
    sp_free(alloc, envb);
    *out = p;
    return PROVEN_OK;

fail:
    for (int i = 0; i < 3; ++i) if (child[i] != null_h) sp_close(&child[i]);
    sp_close(&null_h);
    sp_close(&p->in_h);
    sp_close(&p->out.h);
    sp_close(&p->err.h);
    sp_close(&p->job);
    sp_close(&p->process);
    sp_close(&p->in_ov.hEvent);
    sp_close(&p->out.ov.hEvent);
    sp_close(&p->err.ov.hEvent);
    if (attrs_init) DeleteProcThreadAttributeList(attrs);
    sp_free(alloc, attrs);
    sp_free(alloc, app);
    sp_free(alloc, line);
    sp_free(alloc, cwd);
    sp_free(alloc, envb);
    sp_free(alloc, p);
    return e;
}

static bool sp_pipe_gone(DWORD e) { return e == ERROR_BROKEN_PIPE || e == ERROR_NO_DATA || e == ERROR_PIPE_NOT_CONNECTED; }

proven_err_t proven_sys_proc_write(proven_sys_proc_t *p, proven_mem_view_t data, proven_time_t until, proven_size_t *written) {
    *written = 0;
    if (!p->in_h) return PROVEN_ERR_INVALID_STATE;
    size_t off = 0;
    for (;;) {
        if (p->in_pending) {
            if (WaitForSingleObject(p->in_ov.hEvent, sp_win_ms(until)) != WAIT_OBJECT_0) {
                *written = off;
                return PROVEN_ERR_TIMEOUT;
            }
            DWORD n = 0;
            const BOOL ok = GetOverlappedResult(p->in_h, &p->in_ov, &n, FALSE);
            if (!ok && GetLastError() == ERROR_IO_INCOMPLETE) continue;
            p->in_pending = false;
            if (!ok) {
                *written = off;
                return sp_pipe_gone(GetLastError()) ? PROVEN_ERR_EOF : PROVEN_ERR_IO;
            }
        }
        if (off == data.size) {
            *written = off;
            return PROVEN_OK;
        }
        const DWORD chunk = (DWORD)((data.size - off) < SP_BUF ? (data.size - off) : SP_BUF);
        memcpy(p->in_buf, data.ptr + off, chunk);
        if (!WriteFile(p->in_h, p->in_buf, chunk, NULL, &p->in_ov) && GetLastError() != ERROR_IO_PENDING) {
            const DWORD e = GetLastError();
            *written = off;
            return sp_pipe_gone(e) ? PROVEN_ERR_EOF : PROVEN_ERR_IO;
        }
        p->in_pending = true;
        off += chunk;     /* taken: the bytes are in this object's buffer */
    }
}

static void sp_finish(HANDLE h, OVERLAPPED *ov, bool *pending) {
    if (!*pending) return;
    DWORD n;
    CancelIoEx(h, ov);
    GetOverlappedResult(h, ov, &n, TRUE);
    *pending = false;
}

proven_err_t proven_sys_proc_close_in(proven_sys_proc_t *p) {
    if (!p->in_h) return PROVEN_OK;
    sp_finish(p->in_h, &p->in_ov, &p->in_pending);
    sp_close(&p->in_h);
    return PROVEN_OK;
}

/* One step of a stream: deliver buffered bytes, take a finished read, or start one.
 * True when something happened (bytes delivered or dropped, or the stream ended). */
static bool sp_step(sp_reader_t *r, proven_mem_mut_t dst, proven_size_t *n) {
    for (int round = 0; round < 4; ++round) {
        if (r->have > r->at) {
            const DWORD avail = r->have - r->at;
            if (dst.size == 0) {
                r->at = r->have;
            } else {
                const DWORD k = (DWORD)(dst.size < avail ? dst.size : avail);
                memcpy(dst.ptr, r->buf + r->at, k);
                r->at += k;
                *n = k;
            }
            return true;
        }
        if (r->eof) return false;
        if (r->pending) {
            DWORD got = 0;
            if (GetOverlappedResult(r->h, &r->ov, &got, FALSE)) {
                r->pending = false;
                r->have = got;
                r->at = 0;
                continue;
            }
            const DWORD e = GetLastError();
            if (e == ERROR_IO_INCOMPLETE) return false;
            r->pending = false;
            r->eof = true;
            sp_close(&r->h);
            return true;
        }
        r->have = r->at = 0;
        if (!ReadFile(r->h, r->buf, SP_BUF, NULL, &r->ov) && GetLastError() != ERROR_IO_PENDING) {
            r->eof = true;
            sp_close(&r->h);
            return true;
        }
        r->pending = true;
    }
    return false;
}

proven_err_t proven_sys_proc_read(proven_sys_proc_t *p, proven_mem_mut_t out, proven_size_t *out_n,
                                  proven_mem_mut_t err, proven_size_t *err_n, proven_time_t until) {
    *out_n = *err_n = 0;
    for (;;) {
        const bool a = sp_step(&p->out, out, out_n);
        const bool b = sp_step(&p->err, err, err_n);
        if (a || b) return PROVEN_OK;
        if (p->out.eof && p->err.eof) return PROVEN_ERR_EOF;
        HANDLE ev[2];
        DWORD k = 0;
        if (p->out.pending) ev[k++] = p->out.ov.hEvent;
        if (p->err.pending) ev[k++] = p->err.ov.hEvent;
        if (k == 0) continue;
        const DWORD w = WaitForMultipleObjects(k, ev, FALSE, sp_win_ms(until));
        if (w == WAIT_TIMEOUT) return PROVEN_ERR_TIMEOUT;
        if (w == WAIT_FAILED) return PROVEN_ERR_IO;
    }
}

proven_err_t proven_sys_proc_wait(proven_sys_proc_t *p, proven_time_t until, int *how, int *code) {
    if (!p->ended) {
        const DWORD w = WaitForSingleObject(p->process, sp_win_ms(until));
        if (w == WAIT_TIMEOUT) return PROVEN_ERR_TIMEOUT;
        if (w != WAIT_OBJECT_0) return PROVEN_ERR_IO;
        DWORD c = 0;
        if (!GetExitCodeProcess(p->process, &c)) return PROVEN_ERR_IO;
        p->ended = true;
        p->code = (int)c;
    }
    *how = 1;
    *code = p->code;
    return PROVEN_OK;
}

proven_err_t proven_sys_proc_kill(proven_sys_proc_t *p, bool tree) {
    if (tree && !p->new_group) return PROVEN_ERR_UNSUPPORTED;
    if (tree) return TerminateJobObject(p->job, 1) ? PROVEN_OK : PROVEN_ERR_IO;
    if (TerminateProcess(p->process, 1)) return PROVEN_OK;
    return WaitForSingleObject(p->process, 0) == WAIT_OBJECT_0 ? PROVEN_OK : PROVEN_ERR_IO;
}

proven_err_t proven_sys_proc_settle(proven_sys_proc_t *p) {
    int how, code;
    if (!p->ended) TerminateProcess(p->process, 1);          /* refused when it is ending already */
    return proven_sys_proc_wait(p, SP_NO_DEADLINE, &how, &code);
}

proven_i64 proven_sys_proc_id(const proven_sys_proc_t *p) { return (proven_i64)p->pid; }

void proven_sys_proc_destroy(proven_allocator_t alloc, proven_sys_proc_t *p) {
    if (!p) return;
    if (p->in_h) sp_finish(p->in_h, &p->in_ov, &p->in_pending);
    if (p->out.h) sp_finish(p->out.h, &p->out.ov, &p->out.pending);
    if (p->err.h) sp_finish(p->err.h, &p->err.ov, &p->err.pending);
    sp_close(&p->in_h);
    sp_close(&p->out.h);
    sp_close(&p->err.h);
    if (p->job) TerminateJobObject(p->job, 1);
    else if (WaitForSingleObject(p->process, 0) != WAIT_OBJECT_0) TerminateProcess(p->process, 1);
    WaitForSingleObject(p->process, INFINITE);
    sp_close(&p->job);
    sp_close(&p->process);
    sp_close(&p->in_ov.hEvent);
    sp_close(&p->out.ov.hEvent);
    sp_close(&p->err.ov.hEvent);
    sp_free(alloc, p);
}

proven_err_t proven_sys_proc_env_get(proven_allocator_t alloc, proven_sys_proc_env_t *out) {
    memset(out, 0, sizeof *out);
    wchar_t *all = GetEnvironmentStringsW();
    if (!all) return PROVEN_ERR_NOMEM;
    size_t count = 0, bytes = 0;
    for (const wchar_t *e = all; *e; e += wcslen(e) + 1) {
        const int k = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, e, -1, NULL, 0, NULL, NULL);
        if (k <= 0) continue;
        ++count;
        bytes += (size_t)k;
    }
    char *block = sp_alloc(alloc, bytes);
    const char **items = sp_alloc(alloc, (count + 1) * sizeof(char *));
    if (!block || !items) {
        sp_free(alloc, block);
        sp_free(alloc, (void *)items);
        FreeEnvironmentStringsW(all);
        return PROVEN_ERR_NOMEM;
    }
    size_t at = 0, i = 0;
    for (const wchar_t *e = all; *e && i < count; e += wcslen(e) + 1) {
        const int k = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, e, -1, block + at, (int)(bytes - at), NULL, NULL);
        if (k <= 0) continue;
        items[i++] = block + at;
        at += (size_t)k;
    }
    items[i] = NULL;
    FreeEnvironmentStringsW(all);
    out->items = items;
    out->count = i;
    out->block = block;
    out->block_size = bytes;
    out->items_size = (count + 1) * sizeof(char *);
    return PROVEN_OK;
}

void proven_sys_proc_env_free(proven_allocator_t alloc, proven_sys_proc_env_t *env) {
    sp_free(alloc, env->block);
    sp_free(alloc, (void *)env->items);
    memset(env, 0, sizeof *env);
}

proven_err_t proven_sys_proc_check_file(proven_allocator_t alloc, const char *path) {
    proven_err_t e = PROVEN_OK;
    wchar_t *w = sp_wide(alloc, path, &e);
    if (!w) return e == PROVEN_ERR_NOMEM ? e : PROVEN_ERR_NOT_FOUND;
    const DWORD at = GetFileAttributesW(w);
    sp_free(alloc, w);
    if (at == INVALID_FILE_ATTRIBUTES || (at & FILE_ATTRIBUTE_DIRECTORY)) return PROVEN_ERR_NOT_FOUND;
    return PROVEN_OK;
}

#else
/* ============================================================================
 * POSIX
 * ========================================================================== */
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <spawn.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include <pthread.h>

extern char **environ;

#if defined(__linux__) || defined(__FreeBSD__) || defined(__NetBSD__) || defined(__OpenBSD__) || defined(__DragonFly__)
#define SP_HAVE_PIPE2 1
#else
#define SP_HAVE_PIPE2 0
#endif

#if (defined(__GLIBC__) && (__GLIBC__ > 2 || (__GLIBC__ == 2 && __GLIBC_MINOR__ >= 29))) || defined(__APPLE__)
#define SP_HAVE_ADDCHDIR 1
#else
#define SP_HAVE_ADDCHDIR 0
#endif

#if defined(__GLIBC__) && (__GLIBC__ > 2 || (__GLIBC__ == 2 && __GLIBC_MINOR__ >= 34))
#define SP_HAVE_CLOSEFROM 1
#else
#define SP_HAVE_CLOSEFROM 0
#endif

#if !SP_HAVE_PIPE2
/* RFC-0080 section 4: without pipe2 the gap between pipe() and FD_CLOEXEC is closed against the
 * other spawns of this library only; this lock is the library's one piece of global state. */
static pthread_mutex_t sp_spawn_lock = PTHREAD_MUTEX_INITIALIZER;
#endif

struct proven_sys_proc {
    pid_t pid;
    int in_w, out_r, err_r;
    bool new_group, ended, lost;
    bool left;                                        /* it cannot be killed, and was given up */
    int how, code;
};

static proven_err_t sp_errno(int e) {
    switch (e) {
    case ENOENT:
    case ENOTDIR: return PROVEN_ERR_NOT_FOUND;
    case EACCES:
    case EPERM: return PROVEN_ERR_PERMISSION;
    case ENOMEM: return PROVEN_ERR_NOMEM;
    case E2BIG:
    case ENAMETOOLONG: return PROVEN_ERR_INVALID_ARG;
    default: return PROVEN_ERR_IO;
    }
}

static void sp_close_fd(int *fd) {
    if (*fd >= 0) close(*fd);
    *fd = -1;
}

/* A pipe, both ends close-on-exec and 3 or above. Returns an errno value. */
static int sp_pipe(int fds[2]) {
#if SP_HAVE_PIPE2
    if (pipe2(fds, O_CLOEXEC) != 0) return errno;
#else
    if (pipe(fds) != 0) return errno;
    (void)fcntl(fds[0], F_SETFD, FD_CLOEXEC);
    (void)fcntl(fds[1], F_SETFD, FD_CLOEXEC);
#endif
    for (int i = 0; i < 2; ++i) {
        if (fds[i] >= 3) continue;
        const int moved = fcntl(fds[i], F_DUPFD_CLOEXEC, 3);
        if (moved < 0) {
            const int e = errno;
            close(fds[0]);
            close(fds[1]);
            fds[0] = fds[1] = -1;
            return e;
        }
        close(fds[i]);
        fds[i] = moved;
    }
    return 0;
}

static void sp_nonblock(int fd) {
    const int fl = fcntl(fd, F_GETFL);
    if (fl >= 0) (void)fcntl(fd, F_SETFL, fl | O_NONBLOCK);
}

/* `program` made absolute against this process's folder (the child's chdir must not move it). */
/* NULL and *err: out of memory, or the current directory cannot be named. */
static char *sp_absolute(proven_allocator_t a, const char *program, proven_err_t *err) {
    *err = PROVEN_ERR_NOMEM;
    const size_t pl = strlen(program);
    if (program[0] == '/') {
        char *c = sp_alloc(a, pl + 1);
        if (c) memcpy(c, program, pl + 1);
        return c;
    }
    size_t cap = 512;
    for (;;) {
        char *buf = sp_alloc(a, cap + pl + 2);
        if (!buf) return NULL;
        if (getcwd(buf, cap)) {
            const size_t dl = strlen(buf);
            buf[dl] = '/';
            memcpy(buf + dl + 1, program, pl + 1);
            return buf;
        }
        const int e = errno;                          /* the caller's allocator may change it */
        sp_free(a, buf);
        if (e != ERANGE || cap > (1u << 20)) {
            *err = e == ENOENT ? PROVEN_ERR_NOT_FOUND : e == EACCES ? PROVEN_ERR_PERMISSION : PROVEN_ERR_IO;
            return NULL;
        }
        cap *= 2;
    }
}

proven_err_t proven_sys_proc_spawn(proven_allocator_t alloc, const proven_sys_proc_start_t *st, proven_sys_proc_t **out) {
    *out = NULL;
#if !SP_HAVE_ADDCHDIR
    if (st->cwd) return PROVEN_ERR_UNSUPPORTED;
#endif
    proven_sys_proc_t *p = sp_alloc(alloc, sizeof *p);
    if (!p) return PROVEN_ERR_NOMEM;
    memset(p, 0, sizeof *p);
    p->in_w = p->out_r = p->err_r = -1;
    p->new_group = st->new_group;
    int in[2] = { -1, -1 }, outp[2] = { -1, -1 }, errp[2] = { -1, -1 };
    proven_err_t abs_err = PROVEN_OK;
    char *program = sp_absolute(alloc, st->program, &abs_err);
    if (!program) {
        sp_free(alloc, p);
        return abs_err;
    }
    posix_spawn_file_actions_t fa;
    posix_spawnattr_t at;
    bool fa_ok = false, at_ok = false;
    int e = 0;
#if !SP_HAVE_PIPE2
    pthread_mutex_lock(&sp_spawn_lock);
#endif
    if ((e = posix_spawn_file_actions_init(&fa)) != 0) goto fail;
    fa_ok = true;
    if ((e = posix_spawnattr_init(&at)) != 0) goto fail;
    at_ok = true;
#if SP_HAVE_ADDCHDIR
    if (st->cwd && (e = posix_spawn_file_actions_addchdir_np(&fa, st->cwd)) != 0) goto fail;
#endif
    if (st->in == PROVEN_SYS_PROC_PIPE) {
        if ((e = sp_pipe(in)) != 0 || (e = posix_spawn_file_actions_adddup2(&fa, in[0], 0)) != 0) goto fail;
    } else if (st->in == PROVEN_SYS_PROC_NULL) {
        if ((e = posix_spawn_file_actions_addopen(&fa, 0, "/dev/null", O_RDONLY, 0)) != 0) goto fail;
    }
    if (st->out == PROVEN_SYS_PROC_PIPE) {
        if ((e = sp_pipe(outp)) != 0 || (e = posix_spawn_file_actions_adddup2(&fa, outp[1], 1)) != 0) goto fail;
    } else if (st->out == PROVEN_SYS_PROC_NULL) {
        if ((e = posix_spawn_file_actions_addopen(&fa, 1, "/dev/null", O_WRONLY, 0)) != 0) goto fail;
    }
    if (st->err == PROVEN_SYS_PROC_PIPE) {
        if ((e = sp_pipe(errp)) != 0 || (e = posix_spawn_file_actions_adddup2(&fa, errp[1], 2)) != 0) goto fail;
    } else if (st->err == PROVEN_SYS_PROC_NULL) {
        if ((e = posix_spawn_file_actions_addopen(&fa, 2, "/dev/null", O_WRONLY, 0)) != 0) goto fail;
    } else if (st->err == PROVEN_SYS_PROC_MERGE_OUT) {
        if ((e = posix_spawn_file_actions_adddup2(&fa, 1, 2)) != 0) goto fail;
    }
#if SP_HAVE_CLOSEFROM
    if ((e = posix_spawn_file_actions_addclosefrom_np(&fa, 3)) != 0) goto fail;
#endif
    sigset_t mask, def;
    sigemptyset(&mask);
    sigemptyset(&def);
    sigaddset(&def, SIGPIPE);
#ifdef SIGXFSZ
    sigaddset(&def, SIGXFSZ);
#endif
    short flags = POSIX_SPAWN_SETSIGMASK | POSIX_SPAWN_SETSIGDEF;
    if (st->new_group) flags |= POSIX_SPAWN_SETPGROUP;
    if ((e = posix_spawnattr_setsigmask(&at, &mask)) != 0 || (e = posix_spawnattr_setsigdefault(&at, &def)) != 0 ||
        (e = posix_spawnattr_setpgroup(&at, 0)) != 0 || (e = posix_spawnattr_setflags(&at, flags)) != 0)
        goto fail;
    pid_t pid;
    e = posix_spawn(&pid, program, &fa, &at, (char *const *)st->argv, st->envp ? (char *const *)st->envp : environ);
    if (e != 0) goto fail;
#if !SP_HAVE_PIPE2
    pthread_mutex_unlock(&sp_spawn_lock);
#endif
    posix_spawn_file_actions_destroy(&fa);
    posix_spawnattr_destroy(&at);
    sp_free(alloc, program);
    p->pid = pid;
    sp_close_fd(&in[0]);
    sp_close_fd(&outp[1]);
    sp_close_fd(&errp[1]);
    p->in_w = in[1];
    p->out_r = outp[0];
    p->err_r = errp[0];
    if (p->in_w >= 0) {
        sp_nonblock(p->in_w);
#ifdef F_SETNOSIGPIPE
        (void)fcntl(p->in_w, F_SETNOSIGPIPE, 1);
#endif
    }
    if (p->out_r >= 0) sp_nonblock(p->out_r);
    if (p->err_r >= 0) sp_nonblock(p->err_r);
    *out = p;
    return PROVEN_OK;

fail:
#if !SP_HAVE_PIPE2
    pthread_mutex_unlock(&sp_spawn_lock);
#endif
    if (fa_ok) posix_spawn_file_actions_destroy(&fa);
    if (at_ok) posix_spawnattr_destroy(&at);
    for (int i = 0; i < 2; ++i) {
        sp_close_fd(&in[i]);
        sp_close_fd(&outp[i]);
        sp_close_fd(&errp[i]);
    }
    sp_free(alloc, program);
    sp_free(alloc, p);
    return sp_errno(e);
}

/* A write that cannot raise SIGPIPE in this process. */
static ssize_t sp_write(int fd, const void *b, size_t n) {
#ifdef F_SETNOSIGPIPE
    return write(fd, b, n);
#else
    sigset_t pipe_set, before, pending;
    sigemptyset(&pipe_set);
    sigaddset(&pipe_set, SIGPIPE);
    sigemptyset(&pending);
    (void)sigpending(&pending);
    const bool was_pending = sigismember(&pending, SIGPIPE) == 1;
    pthread_sigmask(SIG_BLOCK, &pipe_set, &before);
    const ssize_t k = write(fd, b, n);
    const int saved = errno;
    if (k < 0 && saved == EPIPE && !was_pending) {
        const struct timespec zero = { 0, 0 };
        while (sigtimedwait(&pipe_set, NULL, &zero) == SIGPIPE) {}
    }
    pthread_sigmask(SIG_SETMASK, &before, NULL);
    errno = saved;
    return k;
#endif
}

proven_err_t proven_sys_proc_write(proven_sys_proc_t *p, proven_mem_view_t data, proven_time_t until, proven_size_t *written) {
    *written = 0;
    if (p->in_w < 0) return PROVEN_ERR_INVALID_STATE;
    size_t off = 0;
    for (;;) {
        if (off == data.size) {
            *written = off;
            return PROVEN_OK;
        }
        const ssize_t k = sp_write(p->in_w, data.ptr + off, data.size - off);
        if (k > 0) {
            off += (size_t)k;
            continue;
        }
        if (k < 0 && errno == EINTR) continue;
        *written = off;
        if (k < 0 && errno == EPIPE) return PROVEN_ERR_EOF;
        if (k < 0 && errno != EAGAIN && errno != EWOULDBLOCK) return PROVEN_ERR_IO;
        for (;;) {
            const long long ms = sp_ms_left(until);
            if (ms == 0) return PROVEN_ERR_TIMEOUT;
            struct pollfd pf = { p->in_w, POLLOUT, 0 };
            const int r = poll(&pf, 1, (int)ms);
            if (r < 0 && errno == EINTR) continue;
            if (r < 0) return PROVEN_ERR_IO;
            if (r == 0) return PROVEN_ERR_TIMEOUT;
            break;
        }
    }
}

proven_err_t proven_sys_proc_close_in(proven_sys_proc_t *p) {
    sp_close_fd(&p->in_w);
    return PROVEN_OK;
}

/* One read from a ready pipe into `dst` (or dropped). True when something happened. */
static bool sp_take(int *fd, proven_mem_mut_t dst, proven_size_t *n) {
    unsigned char scratch[4096];
    void *to = dst.size ? (void *)dst.ptr : (void *)scratch;
    const size_t cap = dst.size ? dst.size : sizeof scratch;
    const ssize_t k = read(*fd, to, cap);
    if (k > 0) {
        if (dst.size) *n = (proven_size_t)k;
        return true;
    }
    if (k < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)) return false;
    sp_close_fd(fd);      /* the end, or an error that ends it */
    return true;
}

proven_err_t proven_sys_proc_read(proven_sys_proc_t *p, proven_mem_mut_t out, proven_size_t *out_n,
                                  proven_mem_mut_t err, proven_size_t *err_n, proven_time_t until) {
    *out_n = *err_n = 0;
    for (;;) {
        struct pollfd pf[2];
        int nf = 0, io = -1, ie = -1;
        if (p->out_r >= 0) { pf[nf] = (struct pollfd){ p->out_r, POLLIN, 0 }; io = nf++; }
        if (p->err_r >= 0) { pf[nf] = (struct pollfd){ p->err_r, POLLIN, 0 }; ie = nf++; }
        if (nf == 0) return PROVEN_ERR_EOF;
        const long long ms = sp_ms_left(until);
        const int r = poll(pf, (nfds_t)nf, (int)ms);
        if (r < 0 && errno == EINTR) continue;
        if (r < 0) return PROVEN_ERR_IO;
        if (r == 0) return PROVEN_ERR_TIMEOUT;
        bool progress = false;
        if (io >= 0 && pf[io].revents) progress |= sp_take(&p->out_r, out, out_n);
        if (ie >= 0 && pf[ie].revents) progress |= sp_take(&p->err_r, err, err_n);
        if (progress) return PROVEN_OK;
    }
}

/* Whether the child can still be waited for; false when its status is lost (ECHILD). */
static bool sp_check(proven_sys_proc_t *p) {
    if (p->ended) return true;
    if (p->lost) return false;
    for (;;) {
        siginfo_t si;
        memset(&si, 0, sizeof si);
        const int r = waitid(P_PID, (id_t)p->pid, &si, WEXITED | WNOHANG | WNOWAIT);
        if (r < 0 && errno == EINTR) continue;
        if (r < 0) {
            if (errno == ECHILD) p->lost = true;
            return !p->lost;
        }
        if (si.si_pid == p->pid) {
            p->ended = true;
            p->how = si.si_code == CLD_EXITED ? 1 : 2;
            p->code = si.si_status;
        }
        return true;
    }
}

proven_err_t proven_sys_proc_wait(proven_sys_proc_t *p, proven_time_t until, int *how, int *code) {
    long sleep_us = 1000;
    for (;;) {
        if (!sp_check(p)) return PROVEN_ERR_INVALID_STATE;
        if (p->ended) {
            *how = p->how;
            *code = p->code;
            return PROVEN_OK;
        }
        if (until == SP_DONT_WAIT) return PROVEN_ERR_TIMEOUT;
        const proven_time_t now = proven_time_monotonic_now();
        if (until != SP_NO_DEADLINE && now >= until) return PROVEN_ERR_TIMEOUT;
        long long ns = (long long)sleep_us * 1000;
        if (until != SP_NO_DEADLINE && until - now < ns) ns = until - now;
        const struct timespec ts = { (time_t)(ns / 1000000000), (long)(ns % 1000000000) };
        (void)nanosleep(&ts, NULL);
        if (sleep_us < 10000) sleep_us *= 2;
        if (sleep_us > 10000) sleep_us = 10000;
    }
}

proven_err_t proven_sys_proc_kill(proven_sys_proc_t *p, bool tree) {
    if (tree && !p->new_group) return PROVEN_ERR_UNSUPPORTED;
    /* A child whose status is lost may have been reaped and its id reused: never signal it. */
    if (!sp_check(p)) return PROVEN_ERR_INVALID_STATE;
    if (kill(tree ? -p->pid : p->pid, SIGKILL) == 0 || errno == ESRCH) return PROVEN_OK;
    return sp_errno(errno);
}

proven_err_t proven_sys_proc_settle(proven_sys_proc_t *p) {
    if (p->left) return PROVEN_ERR_TIMEOUT;
    if (!sp_check(p)) return PROVEN_ERR_INVALID_STATE;
    proven_time_t until = SP_NO_DEADLINE;
    if (!p->ended && kill(p->pid, SIGKILL) != 0 && errno != ESRCH) until = proven_time_monotonic_now() + 2 * (proven_time_t)1000000000;
    int how, code;
    const proven_err_t e = proven_sys_proc_wait(p, until, &how, &code);
    if (e == PROVEN_ERR_TIMEOUT) p->left = true;
    return e;
}

proven_i64 proven_sys_proc_id(const proven_sys_proc_t *p) { return (proven_i64)p->pid; }

void proven_sys_proc_destroy(proven_allocator_t alloc, proven_sys_proc_t *p) {
    if (!p) return;
    sp_close_fd(&p->in_w);
    sp_close_fd(&p->out_r);
    sp_close_fd(&p->err_r);
    if (sp_check(p)) {
        /* With a group the zombie still holds its id, so this reaches what it left behind. */
        if (p->new_group) (void)kill(-p->pid, SIGKILL);
        int status;
        if (proven_sys_proc_settle(p) == PROVEN_OK) while (waitpid(p->pid, &status, 0) < 0 && errno == EINTR) {}
    }
    sp_free(alloc, p);
}

proven_err_t proven_sys_proc_env_get(proven_allocator_t alloc, proven_sys_proc_env_t *out) {
    memset(out, 0, sizeof *out);
    size_t n = 0;
    for (char **e = environ; e && *e; ++e) ++n;
    const char **items = sp_alloc(alloc, (n + 1) * sizeof(char *));
    if (!items) return PROVEN_ERR_NOMEM;
    size_t k = 0;
    for (size_t i = 0; i < n; ++i) {
        const char *e = environ[i];
        if (proven_utf8_validate((proven_u8str_view_t){ (const proven_byte_t *)e, strlen(e) }, NULL) != PROVEN_OK) continue;
        items[k++] = e;
    }
    items[k] = NULL;
    out->items = items;
    out->count = k;
    out->items_size = (n + 1) * sizeof(char *);
    return PROVEN_OK;
}

void proven_sys_proc_env_free(proven_allocator_t alloc, proven_sys_proc_env_t *env) {
    sp_free(alloc, (void *)env->items);
    memset(env, 0, sizeof *env);
}

proven_err_t proven_sys_proc_check_file(proven_allocator_t alloc, const char *path) {
    (void)alloc;
    struct stat sb;
    if (stat(path, &sb) != 0 || !S_ISREG(sb.st_mode)) return PROVEN_ERR_NOT_FOUND;
    return access(path, X_OK) == 0 ? PROVEN_OK : PROVEN_ERR_PERMISSION;
}

#endif /* POSIX */

#endif /* PROVEN_FREESTANDING */
