/* SPDX-License-Identifier: MIT */
#if !defined(_WIN32) && !defined(_WIN64)
#if defined(__linux__) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE   /* accept4: a connection that is non-blocking and close-on-exec from birth */
#endif
#ifndef _DEFAULT_SOURCE
#define _DEFAULT_SOURCE
#endif
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#endif

/* The completion ports of proven_sys_net.h: Windows' own, and io_uring on Linux. The sockets
 * themselves are in proven_sys_net.c. */
#include "proven_sys_net.h"

#if !defined(PROVEN_FREESTANDING) && !defined(PROVEN_NO_NET) && (defined(_WIN32) || defined(_WIN64) || PROVEN_SYS_RING)

#include "proven_sys_net_internal.h"
#include <stdatomic.h>
#include <limits.h>
#include <string.h>

#if defined(_WIN32) || defined(_WIN64)
/* ============================================================================
 * I/O completion ports (RFC-0025 step 6), for the event loop
 * ========================================================================== */

_Static_assert(sizeof(proven_sys_net_ov_t) == sizeof(OVERLAPPED), "proven_sys_net_ov_t is an OVERLAPPED");
_Static_assert(_Alignof(proven_sys_net_ov_t) >= _Alignof(OVERLAPPED), "and aligned as one");
_Static_assert(PROVEN_SYS_NET_ACCEPT_AREA >= 2 * (sizeof(struct sockaddr_storage) + 16), "room for AcceptEx's two addresses");
_Static_assert(PROVEN_SYS_NET_VEC_MAX <= 64, "a send's buffers are on the stack");

/* What a datagram receive keeps while in flight: the system writes the message's lengths and
 * flags, the sender and the control data when the receive finishes, not when it starts. */
typedef struct {
    WSAMSG msg;
    WSABUF buf;
    INT fromlen;                  /* for WSARecvFrom, where there is no WSARecvMsg */
    DWORD flags;
    struct sockaddr_storage from;
    union { char b[WSA_CMSG_SPACE(sizeof(DWORD)) * 4]; WSACMSGHDR align; } ctl;
    bool plain;                   /* received with WSARecvFrom: no segment size */
} port_msg_t;
_Static_assert(sizeof(port_msg_t) <= sizeof(proven_sys_net_msg_t), "proven_sys_net_msg_t holds a datagram receive");
_Static_assert(_Alignof(port_msg_t) <= _Alignof(proven_sys_net_msg_t), "and is aligned for it");

/* AcceptEx and ConnectEx are reached through pointers the provider hands out: fetched once for
 * the IP families, with the first socket that asks; a Unix-domain socket asks its own provider
 * each time (rare, and its pointers may differ). */
static INIT_ONCE g_ext_once = INIT_ONCE_STATIC_INIT;
static LPFN_ACCEPTEX g_acceptex;
static LPFN_CONNECTEX g_connectex;

static void ext_fetch(SOCKET s, LPFN_ACCEPTEX *acc, LPFN_CONNECTEX *con) {
    GUID a = WSAID_ACCEPTEX, c = WSAID_CONNECTEX;
    DWORD n = 0;
    if (WSAIoctl(s, SIO_GET_EXTENSION_FUNCTION_POINTER, &a, (DWORD)sizeof a, acc, (DWORD)sizeof *acc, &n, NULL, NULL) != 0) *acc = NULL;
    if (WSAIoctl(s, SIO_GET_EXTENSION_FUNCTION_POINTER, &c, (DWORD)sizeof c, con, (DWORD)sizeof *con, &n, NULL, NULL) != 0) *con = NULL;
}

static BOOL CALLBACK ext_find(PINIT_ONCE once, PVOID param, PVOID *context) {
    (void)once; (void)context;
    ext_fetch(*(const SOCKET *)param, &g_acceptex, &g_connectex);
    return TRUE;
}

static void ext_for(SOCKET s, proven_sys_net_family_t family, LPFN_ACCEPTEX *acc, LPFN_CONNECTEX *con) {
    if (family == PROVEN_SYS_NET_FAMILY_UNIX) { ext_fetch(s, acc, con); return; }
    InitOnceExecuteOnce(&g_ext_once, ext_find, &s, NULL);
    *acc = g_acceptex;
    *con = g_connectex;
}

/* Reasons an operation of the port fails with, beside the socket errors: the system's own codes,
 * which WSAGetOverlappedResult does not always turn into socket errors. */
static proven_sys_net_result_t ov_reason(int e) {
    switch (e) {
        case WSA_OPERATION_ABORTED:      return PROVEN_SYS_NET_CANCELLED;
        case ERROR_NETNAME_DELETED:
        case ERROR_CONNECTION_ABORTED:   return PROVEN_SYS_NET_RESET;
        case ERROR_CONNECTION_REFUSED:   return PROVEN_SYS_NET_REFUSED;
        case ERROR_SEM_TIMEOUT:          return PROVEN_SYS_NET_TIMEOUT;
        case ERROR_NETWORK_UNREACHABLE:
        case ERROR_HOST_UNREACHABLE:     return PROVEN_SYS_NET_UNREACHABLE;
        case ERROR_MORE_DATA:
        case WSAEMSGSIZE:                return PROVEN_SYS_NET_TRUNCATED;    /* a receive: the datagram was cut */
        default:                         return net_reason(e);
    }
}

/* What a start's return says: done at once, under way (the port will report it), or failed. */
static proven_sys_net_result_t ov_started(bool done_now, bool skip) {
    if (done_now) return skip ? PROVEN_SYS_NET_OK : PROVEN_SYS_NET_IN_PROGRESS;
    const int e = WSAGetLastError();
    if (e == WSA_IO_PENDING) return PROVEN_SYS_NET_IN_PROGRESS;
    /* A datagram cut short is a warning of the system's, not a failure: the receive has finished
     * and the port reports it (as failed), which a start that failed at once would not be. */
    if (e == WSAEMSGSIZE && !skip) return PROVEN_SYS_NET_IN_PROGRESS;
    return ov_reason(e);
}

bool proven_sys_net_port_available(void) { return true; }
bool proven_sys_net_port_preferred(void) { return true; }

proven_sys_net_result_t proven_sys_net_port_open(proven_uintptr_t *out) {
    if (!net_ready()) return PROVEN_SYS_NET_ERROR;
    HANDLE h = CreateIoCompletionPort(INVALID_HANDLE_VALUE, NULL, 0, 1);
    if (!h) return PROVEN_SYS_NET_LIMIT;
    *out = (proven_uintptr_t)h;
    return PROVEN_SYS_NET_OK;
}

void proven_sys_net_port_close(proven_uintptr_t port) { CloseHandle((HANDLE)port); }

proven_sys_net_result_t proven_sys_net_port_bind(proven_uintptr_t port, proven_sys_socket_t sock, bool allow_skip, bool *skip) {
    *skip = false;
    if (!CreateIoCompletionPort((HANDLE)sock, (HANDLE)port, 0, 0)) {
        /* Bound already: a handle is bound once for its life, and the caller's rule is one loop
         * per socket. */
        if (GetLastError() != ERROR_INVALID_PARAMETER) return PROVEN_SYS_NET_ERROR;
    }
    /* Not reporting what finishes at once is safe only when every provider on the socket's path
     * hands out real handles (no layered provider of the old kind). Asked again for a socket bound
     * already: the answer is the same, and the caller learns it. */
    if (!allow_skip) return PROVEN_SYS_NET_OK;
    WSAPROTOCOL_INFOW info;
    int len = (int)sizeof info;
    if (getsockopt((SOCKET)sock, SOL_SOCKET, SO_PROTOCOL_INFOW, (char *)&info, &len) == 0 && (info.dwServiceFlags1 & XP1_IFS_HANDLES) &&
        SetFileCompletionNotificationModes((HANDLE)sock, FILE_SKIP_COMPLETION_PORT_ON_SUCCESS | FILE_SKIP_SET_EVENT_ON_HANDLE))
        *skip = true;
    return PROVEN_SYS_NET_OK;
}

proven_sys_net_result_t proven_sys_net_port_bind_key(proven_uintptr_t port, proven_uintptr_t handle, proven_uintptr_t key) {
    if (!CreateIoCompletionPort((HANDLE)handle, (HANDLE)port, (ULONG_PTR)key, 0)) {
        return PROVEN_SYS_NET_ERROR;
    }
    return PROVEN_SYS_NET_OK;
}

proven_sys_net_result_t proven_sys_net_port_post(proven_uintptr_t port) {
    return PostQueuedCompletionStatus((HANDLE)port, 0, 0, NULL) ? PROVEN_SYS_NET_OK : PROVEN_SYS_NET_LIMIT;
}

proven_sys_net_result_t proven_sys_net_port_wait(proven_uintptr_t port, proven_sys_net_done_t *out, proven_size_t cap,
                                                 int timeout_ms, proven_size_t *count) {
    OVERLAPPED_ENTRY got[64];
    *count = 0;
    if (cap == 0) return PROVEN_SYS_NET_OK;
    if (cap > 64) cap = 64;
    ULONG n = 0;
    if (!GetQueuedCompletionStatusEx((HANDLE)port, got, (ULONG)cap, &n, timeout_ms < 0 ? INFINITE : (DWORD)timeout_ms, FALSE)) {
        const DWORD e = GetLastError();
        return e == WAIT_TIMEOUT ? PROVEN_SYS_NET_OK : PROVEN_SYS_NET_ERROR;
    }
    for (ULONG i = 0; i < n; ++i) {
        OVERLAPPED *o = got[i].lpOverlapped;
        out[i].ov = (proven_sys_net_ov_t *)(void *)o;
        out[i].key = (proven_uintptr_t)got[i].lpCompletionKey;
        out[i].bytes = (proven_u32)got[i].dwNumberOfBytesTransferred;
        /* `Internal` is the request's status once it has completed (an NTSTATUS: negative is a
         * failure, a datagram cut short among them). */
        out[i].failed = o && (LONG)(ULONG)o->Internal < 0;
        out[i].more = false;
    }
    *count = (proven_size_t)n;
    return PROVEN_SYS_NET_OK;
}

proven_sys_net_result_t proven_sys_net_ov_result(proven_sys_socket_t sock, proven_sys_net_ov_t *ov) {
    OVERLAPPED *o = (OVERLAPPED *)(void *)ov;
    if ((ULONG)o->Internal == 0xC0000120u) return PROVEN_SYS_NET_CANCELLED;      /* STATUS_CANCELLED */
    DWORD n = 0, flags = 0;
    if (WSAGetOverlappedResult((SOCKET)sock, o, &n, FALSE, &flags)) return PROVEN_SYS_NET_OK;
    return ov_reason(WSAGetLastError());
}

void proven_sys_net_ov_cancel(proven_uintptr_t port, proven_sys_socket_t sock, proven_sys_net_ov_t *ov) {
    (void)port;
    (void)CancelIoEx((HANDLE)sock, (OVERLAPPED *)(void *)ov);
}

proven_sys_net_result_t proven_sys_net_ov_recv(proven_uintptr_t port, proven_sys_socket_t sock, proven_sys_net_ov_t *ov, void *buf, proven_size_t cap,
                                               bool skip, proven_u32 *bytes) {
    (void)port;
    /* The WSABUF may be on the stack: the provider takes it before the call returns. */
    WSABUF b = { .len = cap > 0 ? (ULONG)clamp_len(cap) : 0, .buf = (CHAR *)buf };
    DWORD n = 0, flags = 0;
    memset(ov, 0, sizeof *ov);
    const bool now = WSARecv((SOCKET)sock, &b, 1, &n, &flags, (OVERLAPPED *)(void *)ov, NULL) == 0;
    *bytes = (proven_u32)n;
    return ov_started(now, skip);
}

proven_sys_net_result_t proven_sys_net_ov_send(proven_uintptr_t port, proven_sys_socket_t sock, proven_sys_net_ov_t *ov, proven_sys_net_keep_t *keep,
                                               const proven_sys_net_vec_t *vec, proven_size_t count, bool skip, proven_u32 *bytes) {
    (void)port;
    (void)keep;                         /* the provider takes the WSABUFs before the call returns */
    WSABUF b[PROVEN_SYS_NET_VEC_MAX];
    if (count > PROVEN_SYS_NET_VEC_MAX) count = PROVEN_SYS_NET_VEC_MAX;
    for (proven_size_t i = 0; i < count; ++i) { b[i].len = (ULONG)clamp_len(vec[i].len); b[i].buf = (CHAR *)(proven_uintptr_t)vec[i].ptr; }
    DWORD n = 0;
    memset(ov, 0, sizeof *ov);
    const bool now = WSASend((SOCKET)sock, b, (DWORD)count, &n, 0, (OVERLAPPED *)(void *)ov, NULL) == 0;
    *bytes = (proven_u32)n;
    return ov_started(now, skip);
}

proven_sys_net_result_t proven_sys_net_ov_accept(proven_uintptr_t port, proven_sys_socket_t listener, proven_sys_net_family_t family, proven_sys_net_ov_t *ov,
                                                 void *area, bool skip, proven_sys_socket_t *accepted) {
    (void)port;
    *accepted = PROVEN_SYS_SOCKET_INVALID;
    LPFN_ACCEPTEX accept_ex = NULL;
    LPFN_CONNECTEX connect_ex = NULL;
    ext_for((SOCKET)listener, family, &accept_ex, &connect_ex);
    if (!accept_ex) return PROVEN_SYS_NET_UNSUPPORTED;
    const int af = native_family(family);
    if (af < 0) return PROVEN_SYS_NET_ADDR_INVALID;
    SOCKET s = native_open(af, SOCK_STREAM);
    if (s == INVALID_SOCKET) return net_fail();
    const DWORD each = (DWORD)(sizeof(struct sockaddr_storage) + 16);
    DWORD n = 0;
    memset(ov, 0, sizeof *ov);
    /* No data with the accept: a client that connects and says nothing would hold it. */
    const bool now = accept_ex((SOCKET)listener, s, area, 0, each, each, &n, (OVERLAPPED *)(void *)ov) != FALSE;
    const proven_sys_net_result_t r = ov_started(now, skip);
    if (r != PROVEN_SYS_NET_OK && r != PROVEN_SYS_NET_IN_PROGRESS) { closesocket(s); return r; }
    *accepted = (proven_sys_socket_t)s;
    return r;
}

proven_sys_net_result_t proven_sys_net_ov_accept_done(proven_sys_socket_t listener, proven_sys_socket_t accepted) {
    SOCKET l = (SOCKET)listener;
    if (setsockopt((SOCKET)accepted, SOL_SOCKET, SO_UPDATE_ACCEPT_CONTEXT, (const char *)&l, (int)sizeof l) != 0) return net_fail();
    return native_prepare_accepted((SOCKET)accepted) ? PROVEN_SYS_NET_OK : PROVEN_SYS_NET_ERROR;
}

proven_sys_net_result_t proven_sys_net_ov_connect_socket(const proven_sys_net_addr_t *addr, proven_sys_socket_t *out) {
    if (!net_ready()) return PROVEN_SYS_NET_ERROR;
    const int af = native_family(addr->family);
    if (af < 0) return PROVEN_SYS_NET_ADDR_INVALID;
    SOCKET s = native_open(af, SOCK_STREAM);
    if (s == INVALID_SOCKET) return net_fail();
    if (af != AF_UNIX) {
        /* ConnectEx connects only a socket that is bound. */
        struct sockaddr_storage any;
        memset(&any, 0, sizeof any);
        any.ss_family = (ADDRESS_FAMILY)af;
        const int len = af == AF_INET ? (int)sizeof(struct sockaddr_in) : (int)sizeof(struct sockaddr_in6);
        if (bind(s, (const struct sockaddr *)&any, len) != 0) {
            const proven_sys_net_result_t r = net_fail();
            closesocket(s);
            return r;
        }
    }
    *out = (proven_sys_socket_t)s;
    return PROVEN_SYS_NET_OK;
}

proven_sys_net_result_t proven_sys_net_ov_connect(proven_uintptr_t port, proven_sys_socket_t sock, const proven_sys_net_addr_t *addr, proven_sys_net_ov_t *ov,
                                                  bool skip) {
    (void)port;
    struct sockaddr_storage ss;
    const proven_native_len_t len = to_native(addr, &ss);
    if (len == 0) return PROVEN_SYS_NET_ADDR_INVALID;
    if (addr->family == PROVEN_SYS_NET_FAMILY_UNIX) {
        /* Not an operation of the port: a local connect, made blocking for its moment. */
        u_long off = 0, on = 1;
        (void)ioctlsocket((SOCKET)sock, FIONBIO, &off);
        const int rc = connect((SOCKET)sock, (const struct sockaddr *)&ss, len);
        const proven_sys_net_result_t r = rc == 0 ? PROVEN_SYS_NET_OK : net_fail();
        (void)ioctlsocket((SOCKET)sock, FIONBIO, &on);
        return r;
    }
    LPFN_ACCEPTEX accept_ex = NULL;
    LPFN_CONNECTEX connect_ex = NULL;
    ext_for((SOCKET)sock, addr->family, &accept_ex, &connect_ex);
    if (!connect_ex) return PROVEN_SYS_NET_UNSUPPORTED;
    DWORD n = 0;
    memset(ov, 0, sizeof *ov);
    const bool now = connect_ex((SOCKET)sock, (const struct sockaddr *)&ss, len, NULL, 0, &n, (OVERLAPPED *)(void *)ov) != FALSE;
    const proven_sys_net_result_t r = ov_started(now, skip);
    return r == PROVEN_SYS_NET_OK ? proven_sys_net_ov_connect_done(sock) : r;
}

proven_sys_net_result_t proven_sys_net_ov_connect_done(proven_sys_socket_t sock) {
    /* Without this the socket does not know it is connected: getpeername and shutdown fail. */
    if (setsockopt((SOCKET)sock, SOL_SOCKET, SO_UPDATE_CONNECT_CONTEXT, NULL, 0) != 0) return net_fail();
    return PROVEN_SYS_NET_OK;
}

proven_sys_net_result_t proven_sys_net_ov_recv_msg(proven_uintptr_t port, proven_sys_socket_t sock, proven_sys_net_ov_t *ov, proven_sys_net_msg_t *msg,
                                                   void *buf, proven_size_t cap, bool skip, proven_u32 *bytes) {
    (void)port;
    port_msg_t *m = (port_msg_t *)(void *)msg;
    SOCKET s = (SOCKET)sock;
    const LPFN_WSARECVMSG recvmsg_fn = net_recvmsg(s);
    memset(m, 0, sizeof *m);
    m->buf.len = (ULONG)clamp_len(cap);
    m->buf.buf = (CHAR *)buf;
    DWORD n = 0;
    bool now;
    memset(ov, 0, sizeof *ov);
    if (!recvmsg_fn || net_segments_off()) {
        m->plain = true;
        m->fromlen = (INT)sizeof m->from;
        now = WSARecvFrom(s, &m->buf, 1, &n, &m->flags, (struct sockaddr *)&m->from, &m->fromlen, (OVERLAPPED *)(void *)ov, NULL) == 0;
    } else {
        m->msg.name = (LPSOCKADDR)&m->from;
        m->msg.namelen = (INT)sizeof m->from;
        m->msg.lpBuffers = &m->buf;
        m->msg.dwBufferCount = 1;
        m->msg.Control.buf = m->ctl.b;
        m->msg.Control.len = (ULONG)sizeof m->ctl.b;
        now = recvmsg_fn(s, &m->msg, &n, (OVERLAPPED *)(void *)ov, NULL) == 0;
    }
    *bytes = (proven_u32)n;
    return ov_started(now, skip);
}

void proven_sys_net_ov_msg_done(const proven_sys_net_msg_t *msg, proven_u32 bytes, proven_size_t *seg, proven_u8 *ecn, proven_sys_net_addr_t *from) {
    const port_msg_t *m = (const port_msg_t *)(const void *)msg;
    *seg = 0;
    if (ecn) *ecn = 0;
    if (from) from_native(&m->from, m->plain ? m->fromlen : m->msg.namelen, from);
    if (m->plain) return;
    WSAMSG copy = m->msg;
    for (WSACMSGHDR *c = WSA_CMSG_FIRSTHDR(&copy); c; c = WSA_CMSG_NXTHDR(&copy, c)) {
        if (c->cmsg_len < sizeof(WSACMSGHDR)) break;          /* nothing written there */
        const int mark = ecn_of(c);
        if (mark >= 0) { if (ecn) *ecn = (proven_u8)mark; continue; }
        if (c->cmsg_level != IPPROTO_UDP || c->cmsg_type != UDP_COALESCED_INFO) continue;
        DWORD size = 0;
        memcpy(&size, WSA_CMSG_DATA(c), sizeof size);
        if (size > 0 && (proven_size_t)size < bytes) *seg = (proven_size_t)size;
    }
}

proven_sys_net_result_t proven_sys_net_port_attach(proven_uintptr_t port, proven_sys_socket_t sock) {
    if (CreateIoCompletionPort((HANDLE)sock, (HANDLE)port, 0, 0)) return PROVEN_SYS_NET_OK;
    return GetLastError() == ERROR_INVALID_PARAMETER ? PROVEN_SYS_NET_EXISTS : PROVEN_SYS_NET_ERROR;
}

proven_sys_net_result_t proven_sys_net_sock_kind(proven_sys_socket_t sock, bool *stream, bool *listening) {
    int type = 0, acc = 0;
    int len = (int)sizeof type;
    *stream = *listening = false;
    if (getsockopt((SOCKET)sock, SOL_SOCKET, SO_TYPE, (char *)&type, &len) != 0) return net_fail();
    len = (int)sizeof acc;
    if (getsockopt((SOCKET)sock, SOL_SOCKET, SO_ACCEPTCONN, (char *)&acc, &len) != 0) acc = 0;
    *stream = type == SOCK_STREAM;
    *listening = acc != 0;
    return PROVEN_SYS_NET_OK;
}

/* The words of a proven_sys_net_evt_t. */
typedef struct {
    HANDLE event;               /* auto-reset: the pool's wait takes the signal */
    PTP_WAIT wait;
    HANDLE port;
    OVERLAPPED *marker;
    volatile LONG posted;       /* the pool posted the marker; the port has not reported it yet */
} port_evt_t;
_Static_assert(sizeof(port_evt_t) <= sizeof(proven_sys_net_evt_t), "proven_sys_net_evt_t holds an event, a wait and a marker");

#if defined(__i386__) && (defined(__GNUC__) || defined(__clang__))
#define NET_ALIGN_STACK __attribute__((force_align_arg_pointer))
#else
#define NET_ALIGN_STACK
#endif

NET_ALIGN_STACK static VOID CALLBACK evt_fired(PTP_CALLBACK_INSTANCE inst, PVOID ctx, PTP_WAIT wait, TP_WAIT_RESULT result) {
    (void)inst; (void)wait; (void)result;
    port_evt_t *e = ctx;
    InterlockedExchange(&e->posted, 1);
    /* Out of memory for the packet: the notice is lost, as the caller's next arm would find out. */
    if (!PostQueuedCompletionStatus(e->port, 0, 0, e->marker)) InterlockedExchange(&e->posted, 0);
}

proven_sys_net_result_t proven_sys_net_evt_open(proven_sys_net_evt_t *evt, proven_uintptr_t port, proven_sys_net_ov_t *marker) {
    port_evt_t *e = (port_evt_t *)(void *)evt;
    memset(evt, 0, sizeof *evt);
    e->port = (HANDLE)port;
    e->marker = (OVERLAPPED *)(void *)marker;
    e->event = CreateEventW(NULL, FALSE, FALSE, NULL);
    if (!e->event) return PROVEN_SYS_NET_LIMIT;
    e->wait = CreateThreadpoolWait(evt_fired, e, NULL);
    if (!e->wait) { CloseHandle(e->event); e->event = NULL; return PROVEN_SYS_NET_LIMIT; }
    return PROVEN_SYS_NET_OK;
}

proven_sys_net_result_t proven_sys_net_evt_arm(proven_sys_net_evt_t *evt, proven_sys_socket_t sock, proven_u8 want) {
    port_evt_t *e = (port_evt_t *)(void *)evt;
    long mask = FD_CLOSE;
    /* A connect is asked about only while there is one: of a socket connected long ago the
     * system might record it on every arm. */
    if (!native_connected(sock)) mask |= FD_CONNECT;
    if (want & PROVEN_SYS_NET_READABLE) mask |= FD_READ | FD_ACCEPT;
    if (want & PROVEN_SYS_NET_WRITABLE) mask |= FD_WRITE;
    /* A new selection clears the socket's record and records what holds now, so a condition
     * that held before the arm is noticed. */
    if (WSAEventSelect((SOCKET)sock, e->event, mask) != 0) return net_fail();
    SetThreadpoolWait(e->wait, e->event, NULL);
    return PROVEN_SYS_NET_OK;
}

void proven_sys_net_evt_taken(proven_sys_net_evt_t *evt) {
    InterlockedExchange(&((port_evt_t *)(void *)evt)->posted, 0);
}

bool proven_sys_net_evt_disarm(proven_sys_net_evt_t *evt, proven_sys_socket_t sock) {
    port_evt_t *e = (port_evt_t *)(void *)evt;
    if (!e->wait) return false;
    SetThreadpoolWait(e->wait, NULL, NULL);
    WaitForThreadpoolWaitCallbacks(e->wait, TRUE);
    if (sock != PROVEN_SYS_SOCKET_INVALID) (void)WSAEventSelect((SOCKET)sock, NULL, 0);
    ResetEvent(e->event);
    return InterlockedCompareExchange(&e->posted, 0, 0) != 0;
}

void proven_sys_net_evt_close(proven_sys_net_evt_t *evt) {
    port_evt_t *e = (port_evt_t *)(void *)evt;
    if (e->wait) {
        (void)proven_sys_net_evt_disarm(evt, PROVEN_SYS_SOCKET_INVALID);
        CloseThreadpoolWait(e->wait);
    }
    if (e->event) CloseHandle(e->event);
    memset(evt, 0, sizeof *evt);
}
#endif

#if PROVEN_SYS_RING
/* ---- The port on Linux: io_uring (RFC-0029) ----
 *
 * One ring per port, mapped into the process: the loop writes entries into its submission queue
 * and reads reports from its completion queue; one system call submits what was written and
 * waits for reports. Raw system calls, no liburing. What a report carries back is the entry's
 * `user_data`: the OVERLAPPED's address (proven_sys_net_ov_t), or RING_WAKE for the waker - an
 * eventfd with a read always in flight - or RING_IGNORE for an entry whose report means nothing
 * (a cancel's). The OVERLAPPED keeps the report's result and what kind of entry it was. */

#include <linux/io_uring.h>
#include <sys/eventfd.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <limits.h>
#include <stdlib.h>

#ifndef IORING_ASYNC_CANCEL_ALL
#define IORING_ASYNC_CANCEL_ALL (1U << 0)
#endif
#ifndef IORING_ASYNC_CANCEL_ANY
#define IORING_ASYNC_CANCEL_ANY (1U << 2)
#endif
#ifndef IORING_ASYNC_CANCEL_FD
#define IORING_ASYNC_CANCEL_FD (1U << 1)
#endif
#ifndef IORING_FEAT_EXT_ARG
#define IORING_FEAT_EXT_ARG (1U << 8)
#endif
#ifndef IORING_ENTER_EXT_ARG
#define IORING_ENTER_EXT_ARG (1U << 3)
#endif
#ifndef IORING_SETUP_SUBMIT_ALL
#define IORING_SETUP_SUBMIT_ALL (1U << 7)
#endif
#ifndef IORING_SETUP_COOP_TASKRUN
#define IORING_SETUP_COOP_TASKRUN (1U << 8)
#endif

/* Operation numbers are an enum in the header; these are its values (a stable ABI). */
enum { RING_OP_POLL_ADD = 6, RING_OP_SENDMSG = 9, RING_OP_RECVMSG = 10, RING_OP_ACCEPT = 13, RING_OP_ASYNC_CANCEL = 14,
       RING_OP_READ = 22, RING_OP_RECV = 27, RING_OP_SOCKET = 45, RING_OP_SEND_ZC = 47 };
#define RING_REGISTER_PROBE 8u

/* Provided buffers and multishot receives (RFC-0030), as the header of 6.0 has them; ours, so
 * that an older header builds too. A kernel of 6.0 is told by an operation it added (SEND_ZC):
 * multishot receives have no probe of their own. */
#define RING_REGISTER_PBUF_RING 22u
#define RING_RECV_MULTISHOT (1U << 1)            /* IORING_RECV_MULTISHOT, in the entry's ioprio */
#define RING_SQE_BUFFER_SELECT (1U << 5)         /* IOSQE_BUFFER_SELECT */
#define RING_CQE_F_BUFFER (1U << 0)
#define RING_CQE_F_MORE (1U << 1)
#define RING_CQE_BUFFER_SHIFT 16
#define RING_POOL_GROUP 1u
typedef struct { proven_u64 addr; proven_u32 len; proven_u16 bid, resv; } ring_buf_t;   /* the ring's tail is entry 0's resv */
typedef struct { proven_u64 ring_addr; proven_u32 ring_entries; proven_u16 bgid, flags; proven_u64 resv[3]; } ring_buf_reg_t;

/* The probe's layout (struct io_uring_probe, 5.6): ours, so that an older header builds too. */
typedef struct {
    proven_u8 last_op, ops_len;
    proven_u16 resv;
    proven_u32 resv2[3];
    struct { proven_u8 op, resv; proven_u16 flags; proven_u32 resv2; } ops[256];
} ring_probe_t;

typedef struct {
    proven_u64 sigmask;
    proven_u32 sigmask_sz, pad;
    proven_u64 ts;
} ring_getevents_arg_t;

#define RING_WAKE ((proven_u64)0)
#define RING_IGNORE ((proven_u64)1)
#define RING_MULTI ((proven_u64)2)              /* or'd into a multishot receive's OVERLAPPED address (at least 4-aligned) */
#define RING_TRUNCATED INT_MIN                  /* a datagram cut short: what ov_result says TRUNCATED for */

/* What an OVERLAPPED holds here, one word: the kind of entry in its low two bits; above them,
 * while in flight, a datagram receive's message (whose flags say whether the datagram was cut; a
 * msghdr is aligned to at least four bytes), and once reported, the result in the high half. */
enum { RK_IO = 1, RK_POLL, RK_MSG };
#define RK_KIND(ov) ((unsigned)((ov)->w & 3u))
#define RK_HDR(ov) ((const struct msghdr *)(proven_uintptr_t)((ov)->w & ~(proven_u64)3u))

/* A multishot receive's OVERLAPPED is not a kind and a result but the socket's filled buffers, a
 * list through the pool's `next` links: the first and last buffer, how much of the first is taken,
 * whether there are any; whether the receive is in flight, whether it has ended and why. */
#define MS_HEAD(w) ((proven_u16)((w) & 0xffffu))
#define MS_TAIL(w) ((proven_u16)(((w) >> 16) & 0xffffu))
#define MS_OFF(w) ((proven_u32)(((w) >> 32) & 0xffffu))
#define MS_HELD ((proven_u64)1 << 48)
#define MS_ARMED ((proven_u64)1 << 49)
#define MS_ENDED ((proven_u64)1 << 50)
#define MS_REASON(w) ((proven_sys_net_result_t)(((w) >> 56) & 0xffu))
#define MS_LIST(head, tail, off) ((proven_u64)(head) | ((proven_u64)(tail) << 16) | ((proven_u64)(off) << 32))
#define MS_LIST_MASK ((proven_u64)0xffffffffffffu)

#define RING_CANCEL_KEEP 32u

typedef struct {
    int fd, efd;
    proven_u32 sq_entries, cq_entries, to_submit;
    void *sq_map, *cq_map;
    size_t sq_size, cq_size;
    struct io_uring_sqe *sqes;
    size_t sqes_size;
    proven_u32 *sq_head, *sq_tail, *sq_mask, *sq_array;
    proven_u32 *cq_head, *cq_tail, *cq_mask;
    struct io_uring_cqe *cqes;
    proven_u64 wake_buf;                        /* the eventfd read's target */
    /* What found no free entry, for the next wait to try again (ring_retry). */
    bool wake_due, cancel_all_due;
    proven_u32 cancel_n;
    proven_u64 cancel_due[RING_CANCEL_KEEP];    /* by user_data */
    /* The pool of provided buffers (RFC-0030), made at the first need. */
    bool pool_tried, pool_ok;
    proven_u16 pool_tail;                       /* where the next buffer given back goes in the buffer ring */
    proven_u32 pool_count, pool_bytes, pool_held;   /* pool_held: filled buffers not yet given back */
    ring_buf_t *pool_ring;
    size_t pool_ring_size, pool_mem_size;
    proven_byte_t *pool_mem;
    proven_u32 *pool_len;                       /* per buffer: what the kernel put in it */
    proven_u16 *pool_next;                      /* per buffer: the next of the same socket's list */
} ring_t;

typedef struct {
    struct msghdr m;
    struct iovec iov;
    struct sockaddr_storage from;
    union { char b[CMSG_SPACE(sizeof(int)) * 4]; struct cmsghdr align; } ctl;
} ring_msg_t;
_Static_assert(sizeof(ring_msg_t) <= sizeof(proven_sys_net_msg_t), "a datagram receive's message fits its keep");

typedef struct {
    struct msghdr m;
    struct iovec iov[PROVEN_SYS_NET_VEC_MAX];
} ring_keep_t;
_Static_assert(sizeof(ring_keep_t) <= sizeof(proven_sys_net_keep_t), "a send's message fits its keep");

static int ring_setup(unsigned entries, struct io_uring_params *p) { return (int)syscall(__NR_io_uring_setup, entries, p); }
static int ring_enter(int fd, unsigned submit, unsigned min_complete, unsigned flags, const void *arg, size_t argsz) {
    return (int)syscall(__NR_io_uring_enter, fd, submit, min_complete, flags, arg, argsz);
}

static void ring_unmap(ring_t *r) {
    if (r->sqes && r->sqes != MAP_FAILED) munmap(r->sqes, r->sqes_size);
    if (r->cq_map && r->cq_map != MAP_FAILED && r->cq_map != r->sq_map) munmap(r->cq_map, r->cq_size);
    if (r->sq_map && r->sq_map != MAP_FAILED) munmap(r->sq_map, r->sq_size);
}

/* A ring of `sq` entries and `cq` reports, mapped; false when the kernel refuses. */
static bool ring_open(ring_t *r, unsigned sq, unsigned cq) {
    memset(r, 0, sizeof *r);
    r->fd = r->efd = -1;
    struct io_uring_params p;
    memset(&p, 0, sizeof p);
    p.flags = IORING_SETUP_CQSIZE | IORING_SETUP_SUBMIT_ALL | IORING_SETUP_COOP_TASKRUN;
    p.cq_entries = cq;
    int fd = ring_setup(sq, &p);
    if (fd < 0 && errno == EINVAL) {                /* an older kernel: without the flags of 5.18 and 5.19 */
        memset(&p, 0, sizeof p);
        p.flags = IORING_SETUP_CQSIZE;
        p.cq_entries = cq;
        fd = ring_setup(sq, &p);
    }
    if (fd < 0) return false;
    r->fd = fd;
    r->sq_entries = p.sq_entries;
    r->cq_entries = p.cq_entries;
    r->sq_size = p.sq_off.array + p.sq_entries * sizeof(proven_u32);
    r->cq_size = p.cq_off.cqes + p.cq_entries * sizeof(struct io_uring_cqe);
    if (p.features & IORING_FEAT_SINGLE_MMAP) {
        if (r->cq_size > r->sq_size) r->sq_size = r->cq_size;
        r->cq_size = r->sq_size;
    }
    r->sq_map = mmap(NULL, r->sq_size, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_POPULATE, fd, IORING_OFF_SQ_RING);
    if (r->sq_map == MAP_FAILED) { close(fd); return false; }
    r->cq_map = (p.features & IORING_FEAT_SINGLE_MMAP) ? r->sq_map
              : mmap(NULL, r->cq_size, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_POPULATE, fd, IORING_OFF_CQ_RING);
    r->sqes_size = p.sq_entries * sizeof(struct io_uring_sqe);
    r->sqes = mmap(NULL, r->sqes_size, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_POPULATE, fd, IORING_OFF_SQES);
    if (r->cq_map == MAP_FAILED || r->sqes == MAP_FAILED) { ring_unmap(r); close(fd); return false; }
    char *sqp = r->sq_map, *cqp = r->cq_map;
    r->sq_head = (proven_u32 *)(void *)(sqp + p.sq_off.head);
    r->sq_tail = (proven_u32 *)(void *)(sqp + p.sq_off.tail);
    r->sq_mask = (proven_u32 *)(void *)(sqp + p.sq_off.ring_mask);
    r->sq_array = (proven_u32 *)(void *)(sqp + p.sq_off.array);
    r->cq_head = (proven_u32 *)(void *)(cqp + p.cq_off.head);
    r->cq_tail = (proven_u32 *)(void *)(cqp + p.cq_off.tail);
    r->cq_mask = (proven_u32 *)(void *)(cqp + p.cq_off.ring_mask);
    r->cqes = (struct io_uring_cqe *)(void *)(cqp + p.cq_off.cqes);
    /* Entry i of the array names submission slot i, for good: slots are used in order. */
    for (proven_u32 i = 0; i < p.sq_entries; ++i) r->sq_array[i] = i;
    /* What the kernel must have: reports never dropped, entries read at submission, and a wait
     * with a time limit. */
    const proven_u32 need = IORING_FEAT_NODROP | IORING_FEAT_SUBMIT_STABLE | IORING_FEAT_EXT_ARG;
    if ((p.features & need) != need) { ring_unmap(r); close(fd); return false; }
    return true;
}

/* Submit what was written; with `wait`, also wait up to `ms` (negative: no limit) for a report. */
static int ring_submit(ring_t *r, bool wait, int ms) {
    unsigned flags = wait ? IORING_ENTER_GETEVENTS : 0;
    ring_getevents_arg_t arg;
    struct __kernel_timespec ts;
    const void *argp = NULL;
    size_t argsz = 0;
    if (wait && ms >= 0) {
        ts.tv_sec = ms / 1000;
        ts.tv_nsec = (long long)(ms % 1000) * 1000000;
        memset(&arg, 0, sizeof arg);
        arg.ts = (proven_u64)(proven_uintptr_t)&ts;
        flags |= IORING_ENTER_EXT_ARG;
        argp = &arg;
        argsz = sizeof arg;
    }
    for (;;) {
        const int n = ring_enter(r->fd, r->to_submit, wait && ms != 0 ? 1u : 0u, flags, argp, argsz);
        if (n >= 0) { r->to_submit -= (proven_u32)n > r->to_submit ? r->to_submit : (proven_u32)n; return 0; }
        if (errno == ETIME || errno == EINTR) return 0;
        if (errno == EBUSY || errno == EAGAIN) return 0;     /* reports to take first: the caller reaps */
        return -errno;
    }
}

/* A free submission entry, zeroed; written ones are submitted first when the queue is full. */
static struct io_uring_sqe *ring_sqe(ring_t *r) {
    for (int tries = 0; tries < 2; ++tries) {
        const proven_u32 tail = *r->sq_tail;
        const proven_u32 head = __atomic_load_n(r->sq_head, __ATOMIC_ACQUIRE);
        if (tail - head < r->sq_entries) {
            struct io_uring_sqe *e = &r->sqes[tail & *r->sq_mask];
            memset(e, 0, sizeof *e);
            return e;
        }
        (void)ring_submit(r, false, 0);
    }
    return NULL;
}

static void ring_push(ring_t *r) {
    __atomic_store_n(r->sq_tail, *r->sq_tail + 1, __ATOMIC_RELEASE);
    r->to_submit++;
}

static void ring_arm_wake(ring_t *r) {
    struct io_uring_sqe *e = ring_sqe(r);
    r->wake_due = !e;
    if (!e) return;
    e->opcode = RING_OP_READ;
    e->fd = r->efd;
    e->addr = (proven_u64)(proven_uintptr_t)&r->wake_buf;
    e->len = sizeof r->wake_buf;
    e->user_data = RING_WAKE;
    ring_push(r);
}

/* Ask the operation whose user_data is `target` to stop. Without a free entry it is kept for the next
 * wait; more than RING_CANCEL_KEEP of them at once are lost, and those operations end by themselves. */
static void ring_cancel_op(ring_t *r, proven_u64 target) {
    struct io_uring_sqe *e = ring_sqe(r);
    if (!e) {
        if (r->cancel_n < RING_CANCEL_KEEP) r->cancel_due[r->cancel_n++] = target;
        return;
    }
    e->opcode = RING_OP_ASYNC_CANCEL;
    e->user_data = RING_IGNORE;
    e->addr = target;
    ring_push(r);
}

static void ring_cancel_all(ring_t *r) {
    struct io_uring_sqe *e = ring_sqe(r);
    r->cancel_all_due = !e;
    if (!e) return;
    e->opcode = RING_OP_ASYNC_CANCEL;
    e->user_data = RING_IGNORE;
    e->rw_flags = (int)IORING_ASYNC_CANCEL_ANY;
    ring_push(r);
}

static bool ring_owes(const ring_t *r) { return r->wake_due || r->cancel_all_due || r->cancel_n > 0; }

static void ring_retry(ring_t *r) {
    if (r->wake_due) ring_arm_wake(r);
    const proven_u32 n = r->cancel_n;
    r->cancel_n = 0;
    for (proven_u32 i = 0; i < n; ++i) ring_cancel_op(r, r->cancel_due[i]);
    if (r->cancel_all_due) ring_cancel_all(r);
}

/* `target` was reported: a cancel kept for it must not reach what is started in its place. */
static void ring_cancel_forget(ring_t *r, proven_u64 target) {
    proven_u32 n = 0;
    for (proven_u32 i = 0; i < r->cancel_n; ++i)
        if (r->cancel_due[i] != target) r->cancel_due[n++] = r->cancel_due[i];
    r->cancel_n = n;
}

static atomic_int g_ring_ok;                    /* 0 not asked, 1 yes, 2 no */
static bool g_ring_multi;                       /* multishot receives (6.0): written before g_ring_ok */

bool proven_sys_net_port_available(void) {
    int v = atomic_load_explicit(&g_ring_ok, memory_order_acquire);
    if (v == 0) {
        bool ok = false;
        ring_t r;
        if (ring_open(&r, 8, 16)) {
            ring_probe_t *probe = calloc(1, sizeof *probe);
            if (probe && syscall(__NR_io_uring_register, r.fd, RING_REGISTER_PROBE, probe, 256) >= 0) {
                static const int need[] = { RING_OP_POLL_ADD, RING_OP_SENDMSG, RING_OP_RECVMSG, RING_OP_ACCEPT, RING_OP_ASYNC_CANCEL,
                                            RING_OP_READ, RING_OP_RECV, RING_OP_SOCKET /* 5.19: cancelling a socket's all */ };
                ok = true;
                for (size_t i = 0; i < sizeof need / sizeof need[0]; ++i)
                    if (need[i] > probe->last_op || !(probe->ops[need[i]].flags & IO_URING_OP_SUPPORTED)) ok = false;
                g_ring_multi = RING_OP_SEND_ZC <= probe->last_op && (probe->ops[RING_OP_SEND_ZC].flags & IO_URING_OP_SUPPORTED);
            }
            free(probe);
            ring_unmap(&r);
            close(r.fd);
        }
        v = ok ? 1 : 2;
        atomic_store_explicit(&g_ring_ok, v, memory_order_release);
    }
    return v == 1;
}

bool proven_sys_net_port_preferred(void) { return proven_sys_net_port_available() && g_ring_multi; }

proven_sys_net_result_t proven_sys_net_port_open(proven_uintptr_t *out) {
    if (!proven_sys_net_port_available()) return PROVEN_SYS_NET_UNSUPPORTED;
    ring_t *r = malloc(sizeof *r);
    if (!r) return PROVEN_SYS_NET_LIMIT;
    if (!ring_open(r, 1024, 8192)) { free(r); return PROVEN_SYS_NET_UNSUPPORTED; }
    r->efd = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
    if (r->efd < 0) { ring_unmap(r); close(r->fd); free(r); return PROVEN_SYS_NET_LIMIT; }
    ring_arm_wake(r);
    *out = (proven_uintptr_t)r;
    return PROVEN_SYS_NET_OK;
}

void proven_sys_net_port_close(proven_uintptr_t port) {
    ring_t *r = (ring_t *)port;
    if (!r) return;
    ring_unmap(r);
    close(r->fd);                               /* the kernel cancels what is left */
    close(r->efd);
    /* The pool after the ring: until the ring is gone the kernel may still write into it. */
    if (r->pool_ring) munmap(r->pool_ring, r->pool_ring_size);
    if (r->pool_mem) munmap(r->pool_mem, r->pool_mem_size);
    free(r->pool_len);
    free(r->pool_next);
    free(r);
}

/* A buffer back into the buffer ring, for the kernel to fill again. */
static void pool_give(ring_t *r, proven_u16 bid) {
    ring_buf_t *b = &r->pool_ring[r->pool_tail & (r->pool_count - 1u)];
    b->addr = (proven_u64)(proven_uintptr_t)(r->pool_mem + (size_t)bid * r->pool_bytes);
    b->len = r->pool_bytes;
    b->bid = bid;
    r->pool_tail++;
    __atomic_store_n(&r->pool_ring[0].resv, r->pool_tail, __ATOMIC_RELEASE);
}

bool proven_sys_net_port_pool(proven_uintptr_t port, proven_size_t count, proven_size_t bytes) {
    ring_t *r = (ring_t *)port;
    if (r->pool_tried) return r->pool_ok;
    r->pool_tried = true;
    if (!g_ring_multi || count == 0 || count > 32768u || (count & (count - 1u)) != 0 || bytes == 0 || bytes > 65536u) return false;
    const size_t page = 4096;
    r->pool_count = (proven_u32)count;
    r->pool_bytes = (proven_u32)bytes;
    r->pool_ring_size = (count * sizeof(ring_buf_t) + page - 1) / page * page;
    r->pool_mem_size = (count * bytes + page - 1) / page * page;
    r->pool_ring = mmap(NULL, r->pool_ring_size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    r->pool_mem = mmap(NULL, r->pool_mem_size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    r->pool_len = calloc(count, sizeof *r->pool_len);
    r->pool_next = calloc(count, sizeof *r->pool_next);
    if (r->pool_ring == MAP_FAILED) r->pool_ring = NULL;
    if (r->pool_mem == MAP_FAILED) r->pool_mem = NULL;
    ring_buf_reg_t reg;
    memset(&reg, 0, sizeof reg);
    reg.ring_addr = (proven_u64)(proven_uintptr_t)r->pool_ring;
    reg.ring_entries = (proven_u32)count;
    reg.bgid = RING_POOL_GROUP;
    if (!r->pool_ring || !r->pool_mem || !r->pool_len || !r->pool_next ||
        syscall(__NR_io_uring_register, r->fd, RING_REGISTER_PBUF_RING, &reg, 1) < 0) {
        if (r->pool_ring) munmap(r->pool_ring, r->pool_ring_size);
        if (r->pool_mem) munmap(r->pool_mem, r->pool_mem_size);
        free(r->pool_len);
        free(r->pool_next);
        r->pool_ring = NULL; r->pool_mem = NULL; r->pool_len = NULL; r->pool_next = NULL;
        return false;
    }
    for (proven_u32 i = 0; i < r->pool_count; ++i) pool_give(r, (proven_u16)i);
    r->pool_ok = true;
    return true;
}

bool proven_sys_net_port_pool_free(proven_uintptr_t port) {
    const ring_t *r = (const ring_t *)port;
    return r->pool_ok && r->pool_held < r->pool_count;
}

proven_size_t proven_sys_net_port_pool_held(proven_uintptr_t port) { return ((const ring_t *)port)->pool_held; }

proven_sys_net_result_t proven_sys_net_port_bind(proven_uintptr_t port, proven_sys_socket_t sock, bool allow_skip, bool *skip) {
    (void)port; (void)sock;
    /* Nothing to bind: every entry names its port. A send on such a socket is tried on the socket
     * first and finishes there when it can, reported by nobody - as a WSASend does on Windows
     * with the skip mode (proven_sys_net_ov_send). */
    *skip = allow_skip;
    return PROVEN_SYS_NET_OK;
}

proven_sys_net_result_t proven_sys_net_port_bind_key(proven_uintptr_t port, proven_uintptr_t handle, proven_uintptr_t key) {
    (void)port; (void)handle; (void)key;
    return PROVEN_SYS_NET_UNSUPPORTED;
}

proven_sys_net_result_t proven_sys_net_port_post(proven_uintptr_t port) {
    const ring_t *r = (const ring_t *)port;
    const proven_u64 one = 1;
    for (;;) {
        if (write(r->efd, &one, sizeof one) == (ssize_t)sizeof one) return PROVEN_SYS_NET_OK;
        if (errno == EINTR) continue;
        return errno == EAGAIN ? PROVEN_SYS_NET_OK : PROVEN_SYS_NET_LIMIT;     /* the counter is full: a wake is due anyway */
    }
}

/* A report of a multishot receive: a filled buffer joins the end of its socket's list; the last
 * report says how the receive ended. -EINVAL there is a kernel without multishot receives after
 * all: the pool is not offered again. */
static proven_sys_net_done_t ring_multi_report(ring_t *r, proven_sys_net_ov_t *ov, int res, proven_u32 flags) {
    proven_u64 w = ov->w;
    if (flags & RING_CQE_F_BUFFER) {
        const proven_u16 bid = (proven_u16)(flags >> RING_CQE_BUFFER_SHIFT);
        if (res > 0) {
            r->pool_held++;
            r->pool_len[bid] = (proven_u32)res;
            if (w & MS_HELD) {
                r->pool_next[MS_TAIL(w)] = bid;
                w = (w & ~MS_LIST_MASK) | MS_LIST(MS_HEAD(w), bid, MS_OFF(w));
            } else {
                w = (w & ~MS_LIST_MASK) | MS_LIST(bid, bid, 0) | MS_HELD;
            }
        } else {
            pool_give(r, bid);
        }
    }
    const bool more = (flags & RING_CQE_F_MORE) != 0;
    if (!more) {
        proven_sys_net_result_t why = res > 0 ? PROVEN_SYS_NET_OK : res == 0 ? PROVEN_SYS_NET_EOF : res == -ENOBUFS ? PROVEN_SYS_NET_LIMIT
                                    : res == -ECANCELED ? PROVEN_SYS_NET_CANCELLED : res == -EINVAL ? PROVEN_SYS_NET_UNSUPPORTED : net_reason(-res);
        if (why == PROVEN_SYS_NET_UNSUPPORTED) r->pool_ok = false;
        w = (w & ~(MS_ARMED | ((proven_u64)0xffu << 56))) | MS_ENDED | ((proven_u64)(proven_u8)why << 56);
    }
    ov->w = w;
    return (proven_sys_net_done_t){ .ov = ov, .bytes = res > 0 ? (proven_u32)res : 0, .failed = false, .more = more };
}

/* Take up to `cap` reports from the completion queue, without a system call. */
static proven_size_t ring_reap(ring_t *r, proven_sys_net_done_t *out, proven_size_t cap) {
    proven_size_t n = 0;
    proven_u32 head = *r->cq_head;
    const proven_u32 tail = __atomic_load_n(r->cq_tail, __ATOMIC_ACQUIRE);
    bool rearm = false;
    while (head != tail && n < cap) {
        const struct io_uring_cqe *c = &r->cqes[head & *r->cq_mask];
        const proven_u64 ud = c->user_data;
        const int res = c->res;
        head++;
        if (ud == RING_IGNORE) continue;
        if (ud == RING_WAKE) {
            rearm = true;
            out[n++] = (proven_sys_net_done_t){ .ov = NULL, .bytes = 0, .failed = false };
            continue;
        }
        if (r->cancel_n > 0 && !(c->flags & RING_CQE_F_MORE)) ring_cancel_forget(r, ud);
        if (ud & RING_MULTI) {
            out[n++] = ring_multi_report(r, (proven_sys_net_ov_t *)(proven_uintptr_t)(ud & ~(proven_u64)3u), res, c->flags);
            continue;
        }
        proven_sys_net_ov_t *ov = (proven_sys_net_ov_t *)(proven_uintptr_t)ud;
        int got = res;
        if (RK_KIND(ov) == RK_MSG && res >= 0 && (RK_HDR(ov)->msg_flags & MSG_TRUNC)) got = RING_TRUNCATED;
        ov->w = ((proven_u64)(proven_u32)got << 32) | RK_KIND(ov);
        const bool failed = got < 0;
        out[n++] = (proven_sys_net_done_t){ .ov = ov, .bytes = failed || RK_KIND(ov) == RK_POLL ? 0 : (proven_u32)got, .failed = failed };
    }
    __atomic_store_n(r->cq_head, head, __ATOMIC_RELEASE);
    if (rearm) ring_arm_wake(r);
    return n;
}

proven_sys_net_result_t proven_sys_net_port_wait(proven_uintptr_t port, proven_sys_net_done_t *out, proven_size_t cap,
                                                 int timeout_ms, proven_size_t *count) {
    ring_t *r = (ring_t *)port;
    *count = 0;
    if (cap == 0) return PROVEN_SYS_NET_OK;
    proven_size_t n = ring_reap(r, out, cap);
    if (ring_owes(r)) {
        ring_retry(r);
        if (ring_owes(r) && (timeout_ms < 0 || timeout_ms > 1)) timeout_ms = 1;     /* still no room: soon again */
    }
    /* Entered with GETEVENTS when nothing was there, waiting or not, so that a look that does not
     * wait still asks the kernel for what has finished. With reports in hand the kernel is
     * entered only to submit. */
    if ((n == 0 || r->to_submit > 0) && ring_submit(r, true, n == 0 ? timeout_ms : 0) < 0) return PROVEN_SYS_NET_ERROR;
    if (n < cap) n += ring_reap(r, out + n, cap - n);
    *count = n;
    return PROVEN_SYS_NET_OK;
}

proven_sys_net_result_t proven_sys_net_ov_result(proven_sys_socket_t sock, proven_sys_net_ov_t *ov) {
    (void)sock;
    const int res = (int)(proven_u32)(ov->w >> 32);
    if (res >= 0) return PROVEN_SYS_NET_OK;
    if (res == RING_TRUNCATED) return PROVEN_SYS_NET_TRUNCATED;
    if (res == -ECANCELED) return PROVEN_SYS_NET_CANCELLED;
    return net_reason(-res);
}

void proven_sys_net_ov_cancel(proven_uintptr_t port, proven_sys_socket_t sock, proven_sys_net_ov_t *ov) {
    ring_t *r = (ring_t *)port;
    if (ov) {
        ring_cancel_op(r, (proven_u64)(proven_uintptr_t)ov);
    } else {
        struct io_uring_sqe *e = ring_sqe(r);
        if (!e) {                               /* the socket is about to be closed: this ends its receive and sends too */
            (void)shutdown((int)sock, SHUT_RDWR);
            return;
        }
        e->opcode = RING_OP_ASYNC_CANCEL;
        e->user_data = RING_IGNORE;
        e->fd = (int)sock;
        e->rw_flags = (int)(IORING_ASYNC_CANCEL_FD | IORING_ASYNC_CANCEL_ALL);
        ring_push(r);
    }
    /* Submitted now, not at the next wait: the caller may close the socket as soon as this
     * returns (closing one does not cancel what the ring holds of it, as it does on Windows), and
     * a cancel by descriptor must find the descriptor still open. */
    (void)ring_submit(r, false, 0);
}

void proven_sys_net_port_cancel_all(proven_uintptr_t port) { ring_cancel_all((ring_t *)port); }

static void ov_start(proven_sys_net_ov_t *ov, proven_uintptr_t kind) {
    memset(ov, 0, sizeof *ov);
    ov->w = kind;
}

proven_sys_net_result_t proven_sys_net_ov_recv(proven_uintptr_t port, proven_sys_socket_t sock, proven_sys_net_ov_t *ov, void *buf, proven_size_t cap,
                                               bool skip, proven_u32 *bytes) {
    (void)skip;
    *bytes = 0;
    ring_t *r = (ring_t *)port;
    struct io_uring_sqe *e = ring_sqe(r);
    if (!e) return PROVEN_SYS_NET_LIMIT;
    e->fd = (int)sock;
    e->user_data = (proven_u64)(proven_uintptr_t)ov;
    if (cap == 0) {                             /* done when data has arrived, nothing taken */
        ov_start(ov, RK_POLL);
        e->opcode = RING_OP_POLL_ADD;
        e->rw_flags = POLLIN;
    } else {
        ov_start(ov, RK_IO);
        e->opcode = RING_OP_RECV;
        e->addr = (proven_u64)(proven_uintptr_t)buf;
        e->len = (proven_u32)clamp_len(cap);
    }
    ring_push(r);
    return PROVEN_SYS_NET_IN_PROGRESS;
}

proven_sys_net_result_t proven_sys_net_ov_recv_multi(proven_uintptr_t port, proven_sys_socket_t sock, proven_sys_net_ov_t *ov) {
    ring_t *r = (ring_t *)port;
    if (!r->pool_ok) return PROVEN_SYS_NET_UNSUPPORTED;
    struct io_uring_sqe *e = ring_sqe(r);
    if (!e) return PROVEN_SYS_NET_LIMIT;
    e->opcode = RING_OP_RECV;
    e->fd = (int)sock;
    e->ioprio = RING_RECV_MULTISHOT;
    e->flags = RING_SQE_BUFFER_SELECT;
    e->buf_index = RING_POOL_GROUP;             /* the buffer group, in the same place */
    e->user_data = (proven_u64)(proven_uintptr_t)ov | RING_MULTI;
    ov->w = (ov->w & (MS_LIST_MASK | MS_HELD)) | MS_ARMED;     /* what it held stays, ahead of what comes */
    ring_push(r);
    return PROVEN_SYS_NET_IN_PROGRESS;
}

proven_sys_net_result_t proven_sys_net_ov_read(proven_uintptr_t port, proven_sys_net_ov_t *ov, void *buf, proven_size_t cap, proven_size_t *n) {
    ring_t *r = (ring_t *)port;
    proven_u64 w = ov->w;
    proven_size_t total = 0;
    while (total < cap && (w & MS_HELD)) {
        const proven_u16 bid = MS_HEAD(w);
        proven_u32 off = MS_OFF(w);
        proven_size_t k = r->pool_len[bid] - off;
        if (k > cap - total) k = cap - total;
        memcpy((proven_byte_t *)buf + total, r->pool_mem + (size_t)bid * r->pool_bytes + off, k);
        total += k;
        off += (proven_u32)k;
        if (off < r->pool_len[bid]) { w = (w & ~MS_LIST_MASK) | MS_LIST(bid, MS_TAIL(w), off); break; }
        /* This buffer is taken: back to the pool, and the list starts at the next. */
        if (bid == MS_TAIL(w)) w &= ~(MS_LIST_MASK | MS_HELD);
        else w = (w & ~MS_LIST_MASK) | MS_LIST(r->pool_next[bid], MS_TAIL(w), 0);
        r->pool_held--;
        pool_give(r, bid);
    }
    ov->w = w;
    *n = total;
    if (total > 0) return PROVEN_SYS_NET_OK;
    if (w & MS_ARMED) return PROVEN_SYS_NET_WOULD_BLOCK;
    if (!(w & MS_ENDED)) return PROVEN_SYS_NET_NOT_FOUND;
    const proven_sys_net_result_t why = MS_REASON(w);
    if (why == PROVEN_SYS_NET_OK || why == PROVEN_SYS_NET_LIMIT || why == PROVEN_SYS_NET_CANCELLED || why == PROVEN_SYS_NET_UNSUPPORTED) return PROVEN_SYS_NET_NOT_FOUND;
    return why;
}

unsigned proven_sys_net_ov_held(proven_uintptr_t port, const proven_sys_net_ov_t *ov) {
    const ring_t *r = (const ring_t *)port;
    const proven_u64 w = ov->w;
    if (!(w & MS_HELD)) return 0;
    unsigned k = 1;
    for (proven_u16 b = MS_HEAD(w); b != MS_TAIL(w) && k < 15; b = r->pool_next[b]) ++k;
    return k;
}

void proven_sys_net_ov_cancel_multi(proven_uintptr_t port, proven_sys_net_ov_t *ov) {
    ring_cancel_op((ring_t *)port, (proven_u64)(proven_uintptr_t)ov | RING_MULTI);
}

void proven_sys_net_ov_drop(proven_uintptr_t port, proven_sys_net_ov_t *ov) {
    ring_t *r = (ring_t *)port;
    proven_u64 w = ov->w;
    while (w & MS_HELD) {
        const proven_u16 bid = MS_HEAD(w);
        if (bid == MS_TAIL(w)) w &= ~(MS_LIST_MASK | MS_HELD);
        else w = (w & ~MS_LIST_MASK) | MS_LIST(r->pool_next[bid], MS_TAIL(w), 0);
        r->pool_held--;
        pool_give(r, bid);
    }
    ov->w = w & MS_ARMED;
}

proven_sys_net_result_t proven_sys_net_ov_send(proven_uintptr_t port, proven_sys_socket_t sock, proven_sys_net_ov_t *ov, proven_sys_net_keep_t *keep,
                                               const proven_sys_net_vec_t *vec, proven_size_t count, bool skip, proven_u32 *bytes) {
    *bytes = 0;
    ring_t *r = (ring_t *)port;
    ring_keep_t *k = (ring_keep_t *)(void *)keep;
    if (count > PROVEN_SYS_NET_VEC_MAX) count = PROVEN_SYS_NET_VEC_MAX;
    memset(&k->m, 0, sizeof k->m);
    for (proven_size_t i = 0; i < count; ++i) { k->iov[i].iov_base = (void *)(proven_uintptr_t)vec[i].ptr; k->iov[i].iov_len = vec[i].len; }
    k->m.msg_iov = k->iov;
    k->m.msg_iovlen = count;
    /* With `skip`, what the socket takes now is sent now, as on Windows: the loop and the drivers
     * above it count on a send finishing at once when it can - always handing it to the ring let
     * an HTTP/2 server over TLS take every request of a client that read nothing (RFC-0029). The
     * ring is asked only when the socket is full. */
    if (skip) {
        const ssize_t n = sendmsg((int)sock, &k->m, MSG_DONTWAIT | MSG_NOSIGNAL);
        if (n > 0) { *bytes = (proven_u32)n; return PROVEN_SYS_NET_OK; }
        if (n < 0 && errno != EAGAIN && errno != EWOULDBLOCK) return net_reason(errno);
    }
    struct io_uring_sqe *e = ring_sqe(r);
    if (!e) return PROVEN_SYS_NET_LIMIT;
    ov_start(ov, RK_IO);
    e->opcode = RING_OP_SENDMSG;
    e->fd = (int)sock;
    e->addr = (proven_u64)(proven_uintptr_t)&k->m;
    e->len = 1;
    e->rw_flags = MSG_NOSIGNAL;
    e->user_data = (proven_u64)(proven_uintptr_t)ov;
    ring_push(r);
    return PROVEN_SYS_NET_IN_PROGRESS;
}

proven_sys_net_result_t proven_sys_net_ov_accept(proven_uintptr_t port, proven_sys_socket_t listener, proven_sys_net_family_t family, proven_sys_net_ov_t *ov,
                                                 void *area, bool skip, proven_sys_socket_t *accepted) {
    (void)family; (void)area; (void)skip;
    *accepted = PROVEN_SYS_SOCKET_INVALID;      /* the report's `bytes` is the new socket */
    ring_t *r = (ring_t *)port;
    struct io_uring_sqe *e = ring_sqe(r);
    if (!e) return PROVEN_SYS_NET_LIMIT;
    ov_start(ov, RK_IO);
    e->opcode = RING_OP_ACCEPT;
    e->fd = (int)listener;
    e->rw_flags = SOCK_NONBLOCK | SOCK_CLOEXEC;
    e->user_data = (proven_u64)(proven_uintptr_t)ov;
    ring_push(r);
    return PROVEN_SYS_NET_IN_PROGRESS;
}

proven_sys_net_result_t proven_sys_net_ov_accept_done(proven_sys_socket_t listener, proven_sys_socket_t accepted) {
    (void)listener; (void)accepted;
    return PROVEN_SYS_NET_OK;                   /* accept4's flags made it non-blocking and close-on-exec */
}

proven_sys_net_result_t proven_sys_net_ov_connect_socket(const proven_sys_net_addr_t *addr, proven_sys_socket_t *out) {
    const int af = native_family(addr->family);
    if (af < 0) return PROVEN_SYS_NET_ADDR_INVALID;
    const proven_native_socket_t s = native_open(af, SOCK_STREAM);
    if (s == NATIVE_INVALID) return net_fail();
    *out = (proven_sys_socket_t)s;
    return PROVEN_SYS_NET_OK;
}

/* A connect started now; what is not finished is waited for as writable, through the ring. */
proven_sys_net_result_t proven_sys_net_ov_connect(proven_uintptr_t port, proven_sys_socket_t sock, const proven_sys_net_addr_t *addr, proven_sys_net_ov_t *ov,
                                                  bool skip) {
    (void)skip;
    struct sockaddr_storage ss;
    const proven_native_len_t len = to_native(addr, &ss);
    if (len == 0) return PROVEN_SYS_NET_ADDR_INVALID;
    for (;;) {
        if (connect((proven_native_socket_t)sock, (const struct sockaddr *)&ss, len) == 0) return PROVEN_SYS_NET_OK;
        if (errno == EINTR) continue;           /* it goes on by itself: the next call answers EALREADY */
        break;
    }
    if (errno != EINPROGRESS && errno != EALREADY) return net_reason(errno);
    ring_t *r = (ring_t *)port;
    struct io_uring_sqe *e = ring_sqe(r);
    if (!e) return PROVEN_SYS_NET_LIMIT;
    ov_start(ov, RK_POLL);
    e->opcode = RING_OP_POLL_ADD;
    e->fd = (int)sock;
    e->rw_flags = POLLOUT;
    e->user_data = (proven_u64)(proven_uintptr_t)ov;
    ring_push(r);
    return PROVEN_SYS_NET_IN_PROGRESS;
}

proven_sys_net_result_t proven_sys_net_ov_connect_done(proven_sys_socket_t sock) {
    int err = 0;
    socklen_t len = (socklen_t)sizeof err;
    if (getsockopt((proven_native_socket_t)sock, SOL_SOCKET, SO_ERROR, &err, &len) != 0) return net_fail();
    return err == 0 ? PROVEN_SYS_NET_OK : net_reason(err);
}

proven_sys_net_result_t proven_sys_net_ov_recv_msg(proven_uintptr_t port, proven_sys_socket_t sock, proven_sys_net_ov_t *ov, proven_sys_net_msg_t *msg,
                                                   void *buf, proven_size_t cap, bool skip, proven_u32 *bytes) {
    (void)skip;
    *bytes = 0;
    ring_msg_t *m = (ring_msg_t *)(void *)msg;
    memset(m, 0, sizeof *m);
    m->iov.iov_base = buf;
    m->iov.iov_len = (size_t)clamp_len(cap);
    m->m.msg_name = &m->from;
    m->m.msg_namelen = (socklen_t)sizeof m->from;
    m->m.msg_iov = &m->iov;
    m->m.msg_iovlen = 1;
    m->m.msg_control = m->ctl.b;
    m->m.msg_controllen = sizeof m->ctl.b;
    ring_t *r = (ring_t *)port;
    struct io_uring_sqe *e = ring_sqe(r);
    if (!e) return PROVEN_SYS_NET_LIMIT;
    ov_start(ov, RK_MSG);
    ov->w |= (proven_u64)(proven_uintptr_t)&m->m;
    e->opcode = RING_OP_RECVMSG;
    e->fd = (int)sock;
    e->addr = (proven_u64)(proven_uintptr_t)&m->m;
    e->len = 1;
    e->user_data = (proven_u64)(proven_uintptr_t)ov;
    ring_push(r);
    return PROVEN_SYS_NET_IN_PROGRESS;
}

void proven_sys_net_ov_msg_done(const proven_sys_net_msg_t *msg, proven_u32 bytes, proven_size_t *seg, proven_u8 *ecn, proven_sys_net_addr_t *from) {
    const ring_msg_t *m = (const ring_msg_t *)(const void *)msg;
    *seg = 0;
    if (ecn) *ecn = 0;
    if (from) from_native(&m->from, m->m.msg_namelen, from);
    struct msghdr copy = m->m;
    for (struct cmsghdr *c = CMSG_FIRSTHDR(&copy); c; c = CMSG_NXTHDR(&copy, c)) {
        const int mark = ecn_of(c);
        if (mark >= 0) { if (ecn) *ecn = (proven_u8)mark; continue; }
#if defined(UDP_GRO)
        if (c->cmsg_level != IPPROTO_UDP || c->cmsg_type != UDP_GRO) continue;
        int size = 0;
        memcpy(&size, CMSG_DATA(c), sizeof size);
        if (size > 0 && (proven_u32)size < bytes) *seg = (proven_size_t)size;
#endif
    }
#if !defined(UDP_GRO)
    (void)bytes;
#endif
}
#endif /* PROVEN_SYS_RING */

#else
/* A translation unit must not be empty. */
typedef int proven_sys_net_port_unused_t;
#endif
