/* SPDX-License-Identifier: MIT */
#include "proven_sys_stop.h"

#if !defined(PROVEN_NO_NET)

#if defined(_WIN32) || defined(_WIN64)

#include <windows.h>

/* The handler runs on a thread the system makes for it. `lock` is held, shared, while it calls the
 * function, and exclusively by begin and end: after end returned it calls no more. */
static SRWLOCK g_lock = SRWLOCK_INIT;
static bool g_taken;
static unsigned g_kinds;
static bool (*g_fn)(void *ctx, unsigned kind);
static void *g_ctx;
static HANDLE g_over;                  /* set by end; made once and kept */

#if defined(__i386__) && (defined(__GNUC__) || defined(__clang__))
#define STOP_ALIGN_STACK __attribute__((force_align_arg_pointer))
#else
#define STOP_ALIGN_STACK
#endif

STOP_ALIGN_STACK static BOOL WINAPI stop_handler(DWORD type) {
    unsigned kind;
    bool last = false;                 /* the process ends when this returns */
    switch (type) {
    case CTRL_C_EVENT: kind = PROVEN_SYS_STOP_INTERRUPT; break;
    case CTRL_BREAK_EVENT: kind = PROVEN_SYS_STOP_TERMINATE; break;
    case CTRL_CLOSE_EVENT: case CTRL_LOGOFF_EVENT: case CTRL_SHUTDOWN_EVENT: kind = PROVEN_SYS_STOP_HANGUP; last = true; break;
    default: return FALSE;
    }
    AcquireSRWLockShared(&g_lock);
    const bool mine = g_taken && (g_kinds & kind) && g_fn(g_ctx, kind);
    ReleaseSRWLockShared(&g_lock);
    if (!mine) return FALSE;           /* the next handler: at last the system's, which ends the process */
    if (last) (void)WaitForSingleObject(g_over, INFINITE);      /* the program's time to end, as much as Windows gives */
    return TRUE;
}

bool proven_sys_stop_by_socket(void) { return false; }

proven_sys_stop_result_t proven_sys_stop_begin(unsigned kinds, bool (*fn)(void *ctx, unsigned kind), void *ctx, uintptr_t *socket) {
    (void)socket;
    proven_sys_stop_result_t r = PROVEN_SYS_STOP_OK;
    AcquireSRWLockExclusive(&g_lock);
    if (g_taken) r = PROVEN_SYS_STOP_BUSY;
    else if (!g_over && !(g_over = CreateEventW(NULL, TRUE, FALSE, NULL))) r = PROVEN_SYS_STOP_ERROR;
    else {
        ResetEvent(g_over);
        g_kinds = kinds; g_fn = fn; g_ctx = ctx; g_taken = true;
    }
    ReleaseSRWLockExclusive(&g_lock);
    /* Outside the lock: the system holds its own while a handler runs. */
    if (r == PROVEN_SYS_STOP_OK && !SetConsoleCtrlHandler(stop_handler, TRUE)) {
        AcquireSRWLockExclusive(&g_lock);
        g_taken = false;
        ReleaseSRWLockExclusive(&g_lock);
        r = PROVEN_SYS_STOP_ERROR;
    }
    return r;
}

void proven_sys_stop_end(void) {
    AcquireSRWLockExclusive(&g_lock);
    g_taken = false;
    if (g_over) SetEvent(g_over);
    ReleaseSRWLockExclusive(&g_lock);
    (void)SetConsoleCtrlHandler(stop_handler, FALSE);
}

STOP_ALIGN_STACK static DWORD WINAPI stop_test_thread(LPVOID p) { return (DWORD)stop_handler((DWORD)(uintptr_t)p); }

bool proven_sys_stop_test_raise(unsigned kind) {
    const DWORD type = kind == PROVEN_SYS_STOP_INTERRUPT ? CTRL_C_EVENT : kind == PROVEN_SYS_STOP_TERMINATE ? CTRL_BREAK_EVENT : CTRL_CLOSE_EVENT;
    AcquireSRWLockShared(&g_lock);
    const bool mine = g_taken && (g_kinds & kind);
    ReleaseSRWLockShared(&g_lock);
    HANDLE t = CreateThread(NULL, 0, stop_test_thread, (LPVOID)(uintptr_t)type, 0, NULL);
    if (!t) return false;
    /* A close waits for end: not joined then. */
    if (!(mine && type == CTRL_CLOSE_EVENT)) (void)WaitForSingleObject(t, INFINITE);
    CloseHandle(t);
    return mine;
}

#else

#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdatomic.h>
#include <sys/socket.h>
#include <unistd.h>

#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0                 /* SO_NOSIGPIPE is set below where that is the way */
#endif

/* The pair is made once and kept for the process's life: a handler that is running while the watch ends
 * writes to a descriptor that is still this one. A child of fork shares the pair; `g_pid` keeps its
 * signals out of the parent's loop. All the handler touches is lock-free. */
static atomic_int g_write = -1;
static atomic_int g_pid;
static int g_read = -1;
static atomic_flag g_busy = ATOMIC_FLAG_INIT;
static unsigned g_kinds;

static const struct { int sig; unsigned kind; } STOP[3] = { { SIGINT, PROVEN_SYS_STOP_INTERRUPT }, { SIGTERM, PROVEN_SYS_STOP_TERMINATE }, { SIGHUP, PROVEN_SYS_STOP_HANGUP } };
static struct sigaction g_before[3];

static void stop_handler(int sig) {
    const int keep = errno;
    const unsigned char kind = sig == SIGINT ? PROVEN_SYS_STOP_INTERRUPT : sig == SIGTERM ? PROVEN_SYS_STOP_TERMINATE : PROVEN_SYS_STOP_HANGUP;
    const int fd = atomic_load_explicit(&g_write, memory_order_relaxed);
    if (fd >= 0 && atomic_load_explicit(&g_pid, memory_order_relaxed) == (int)getpid())
        (void)!send(fd, &kind, 1, MSG_NOSIGNAL | MSG_DONTWAIT);     /* full: there are requests waiting already */
    errno = keep;
}

bool proven_sys_stop_by_socket(void) { return true; }

static bool stop_prepare(int fd) {
    const int fl = fcntl(fd, F_GETFL, 0);
    if (fl < 0 || fcntl(fd, F_SETFL, fl | O_NONBLOCK) != 0 || fcntl(fd, F_SETFD, FD_CLOEXEC) != 0) return false;
#ifdef SO_NOSIGPIPE
    int on = 1;
    (void)setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &on, sizeof on);
#endif
    return true;
}

static bool stop_pair(void) {
    if (g_read >= 0 && atomic_load(&g_pid) == (int)getpid()) return true;
    int p[2];
    if (socketpair(AF_UNIX, SOCK_STREAM, 0, p) != 0) return false;      /* a forked child makes its own */
    if (!stop_prepare(p[0]) || !stop_prepare(p[1])) { close(p[0]); close(p[1]); return false; }
    if (g_read >= 0) close(g_read);
    const int old = atomic_load(&g_write);
    g_read = p[0];
    atomic_store(&g_pid, (int)getpid());
    atomic_store(&g_write, p[1]);
    if (old >= 0) close(old);
    return true;
}

proven_sys_stop_result_t proven_sys_stop_begin(unsigned kinds, bool (*fn)(void *ctx, unsigned kind), void *ctx, uintptr_t *socket) {
    (void)fn; (void)ctx;
    if (atomic_flag_test_and_set(&g_busy)) return PROVEN_SYS_STOP_BUSY;
    int mine = -1;
    if (!stop_pair() || (mine = fcntl(g_read, F_DUPFD_CLOEXEC, 0)) < 0) { atomic_flag_clear(&g_busy); return PROVEN_SYS_STOP_ERROR; }
    unsigned char drop[64];
    while (recv(g_read, drop, sizeof drop, MSG_DONTWAIT) > 0) { }       /* what came for a watch before this one */
    g_kinds = 0;
    for (int i = 0; i < 3; ++i) {
        if (!(kinds & STOP[i].kind)) continue;
        struct sigaction now = { 0 };
        if (sigaction(STOP[i].sig, NULL, &g_before[i]) != 0) continue;
        /* Ignored by whoever started the program (nohup, a shell's background job): it stays so. */
        if (!(g_before[i].sa_flags & SA_SIGINFO) && g_before[i].sa_handler == SIG_IGN) continue;
        now.sa_handler = stop_handler;
        now.sa_flags = SA_RESTART;
        sigemptyset(&now.sa_mask);
        if (sigaction(STOP[i].sig, &now, NULL) == 0) g_kinds |= STOP[i].kind;
    }
    *socket = (uintptr_t)mine;
    return PROVEN_SYS_STOP_OK;
}

void proven_sys_stop_end(void) {
    for (int i = 0; i < 3; ++i) {
        if (!(g_kinds & STOP[i].kind)) continue;
        struct sigaction now;
        /* Only if it is still ours: what the program put there since is the program's. */
        if (sigaction(STOP[i].sig, NULL, &now) == 0 && !(now.sa_flags & SA_SIGINFO) && now.sa_handler == stop_handler)
            (void)sigaction(STOP[i].sig, &g_before[i], NULL);
    }
    g_kinds = 0;
    atomic_flag_clear(&g_busy);
}

bool proven_sys_stop_test_raise(unsigned kind) {
    for (int i = 0; i < 3; ++i) if (STOP[i].kind == kind) return raise(STOP[i].sig) == 0;
    return false;
}

#endif

#endif /* PROVEN_NO_NET */
