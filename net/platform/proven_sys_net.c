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

#include "proven_sys_net.h"

#if !defined(PROVEN_FREESTANDING) && !defined(PROVEN_NO_NET)

#include "proven_sys_net_internal.h"
#include <stdatomic.h>
#include <limits.h>
#include <string.h>

#if defined(_WIN32) || defined(_WIN64)
/* ============================================================================
 * Winsock
 * ========================================================================== */
/* Minimal qWAVE definitions for lazy LoadLibraryW(L"qwave.dll") loading (D-114 4-a, D-115).
 * Defined here rather than including <qos2.h> so the build does not depend on _WIN32_WINNT. */
typedef ULONG proven_qos_flowid_t;
typedef struct { USHORT MajorVersion; USHORT MinorVersion; } proven_qos_version_t;
typedef struct {
    ULONG ConformantDSCPValue;
    ULONG NonConformantDSCPValue;
    ULONG ConformantL2Value;
    ULONG NonConformantL2Value;
} proven_qos_packet_priority_t;
enum {
    PROVEN_QOS_TT_BEST_EFFORT = 0,
    PROVEN_QOS_TT_BACKGROUND = 1,
    PROVEN_QOS_TT_AUDIO_VIDEO = 3,
    PROVEN_QOS_TT_VOICE = 4,
    PROVEN_QOS_QUERY_PACKET_PRIORITY = 1,
    PROVEN_QOS_SET_TRAFFIC_TYPE = 0,
    PROVEN_QOS_SET_OUTGOING_DSCP = 2,
    PROVEN_QOS_NON_ADAPTIVE_FLOW = 0x00000002
};
typedef BOOL (WINAPI *proven_qwave_create_fn)(proven_qos_version_t *, PHANDLE);
typedef BOOL (WINAPI *proven_qwave_close_fn)(HANDLE);
typedef BOOL (WINAPI *proven_qwave_add_fn)(HANDLE, SOCKET, PSOCKADDR, int, DWORD, proven_qos_flowid_t *);
typedef BOOL (WINAPI *proven_qwave_remove_fn)(HANDLE, SOCKET, proven_qos_flowid_t, DWORD);
typedef BOOL (WINAPI *proven_qwave_set_fn)(HANDLE, proven_qos_flowid_t, int, ULONG, PVOID, DWORD, LPOVERLAPPED);
typedef BOOL (WINAPI *proven_qwave_query_fn)(HANDLE, proven_qos_flowid_t, int, PULONG, PVOID, DWORD, LPOVERLAPPED);

static INIT_ONCE g_qwave_once = INIT_ONCE_STATIC_INIT;
static bool g_qwave_loaded;
static proven_qwave_create_fn g_qwave_create;
static proven_qwave_close_fn g_qwave_close;
static proven_qwave_add_fn g_qwave_add;
static proven_qwave_remove_fn g_qwave_remove;
static proven_qwave_set_fn g_qwave_set;
static proven_qwave_query_fn g_qwave_query;

static bool qwave_load_sym(HMODULE dll, const char *name, void *dst) {
    FARPROC p = GetProcAddress(dll, name);
    if (!p) return false;
    memcpy(dst, &p, sizeof p);
    return true;
}

static BOOL CALLBACK qwave_load_once(PINIT_ONCE once, PVOID param, PVOID *context) {
    (void)once; (void)param; (void)context;
    HMODULE dll = LoadLibraryW(L"qwave.dll");
    if (!dll) return TRUE;
    if (qwave_load_sym(dll, "QOSCreateHandle", &g_qwave_create) &&
        qwave_load_sym(dll, "QOSCloseHandle", &g_qwave_close) &&
        qwave_load_sym(dll, "QOSAddSocketToFlow", &g_qwave_add) &&
        qwave_load_sym(dll, "QOSRemoveSocketFromFlow", &g_qwave_remove) &&
        qwave_load_sym(dll, "QOSSetFlow", &g_qwave_set) &&
        qwave_load_sym(dll, "QOSQueryFlow", &g_qwave_query)) {
        g_qwave_loaded = true;
    } else {
        FreeLibrary(dll);
    }
    return TRUE;
}

static bool qwave_ready(void) {
    InitOnceExecuteOnce(&g_qwave_once, qwave_load_once, NULL, NULL);
    return g_qwave_loaded;
}

typedef ULONG (WINAPI *proven_gaa_fn)(ULONG, ULONG, PVOID, PIP_ADAPTER_ADDRESSES_LH, PULONG);

static INIT_ONCE g_iphlp_once = INIT_ONCE_STATIC_INIT;
static bool g_iphlp_loaded;
static proven_gaa_fn g_gaa_fn;

static BOOL CALLBACK iphlp_load_once(PINIT_ONCE once, PVOID param, PVOID *context) {
    (void)once; (void)param; (void)context;
    HMODULE dll = LoadLibraryW(L"iphlpapi.dll");
    if (!dll) return TRUE;
    FARPROC p = GetProcAddress(dll, "GetAdaptersAddresses");
    if (p) {
        memcpy(&g_gaa_fn, &p, sizeof p);
        g_iphlp_loaded = true;
    } else {
        FreeLibrary(dll);
    }
    return TRUE;
}

static bool iphlp_ready(void) {
    InitOnceExecuteOnce(&g_iphlp_once, iphlp_load_once, NULL, NULL);
    return g_iphlp_loaded;
}

static INIT_ONCE g_net_once = INIT_ONCE_STATIC_INIT;
static bool g_net_started;

static BOOL CALLBACK net_start_once(PINIT_ONCE once, PVOID param, PVOID *context) {
    (void)once; (void)param; (void)context;
    WSADATA data;
    g_net_started = WSAStartup(MAKEWORD(2, 2), &data) == 0;
    return TRUE;
}

/* Winsock refuses every call, name resolution included, until WSAStartup has run. Once per
 * process, on first use; never undone - there is no moment at which the library knows the last
 * socket in the process is gone. */
bool net_ready(void) {
    InitOnceExecuteOnce(&g_net_once, net_start_once, NULL, NULL);
    return g_net_started;
}

static int net_last_error(void) { return WSAGetLastError(); }

proven_sys_net_result_t net_reason(int e) {
    switch (e) {
        case WSAEWOULDBLOCK:      return PROVEN_SYS_NET_WOULD_BLOCK;
        case WSAEINPROGRESS:
        case WSAEALREADY:         return PROVEN_SYS_NET_IN_PROGRESS;
        case WSAECONNREFUSED:     return PROVEN_SYS_NET_REFUSED;
        case WSAECONNRESET:
        case WSAECONNABORTED:
        case WSAENETRESET:
        case WSAESHUTDOWN:        return PROVEN_SYS_NET_RESET;
        case WSAETIMEDOUT:        return PROVEN_SYS_NET_TIMEOUT;
        case WSAENETUNREACH:
        case WSAEHOSTUNREACH:
        case WSAENETDOWN:
        case WSAEHOSTDOWN:        return PROVEN_SYS_NET_UNREACHABLE;
        case WSAEADDRINUSE:       return PROVEN_SYS_NET_ADDR_IN_USE;
        case WSAEADDRNOTAVAIL:    return PROVEN_SYS_NET_ADDR_INVALID;
        case WSAEAFNOSUPPORT:
        case WSAEPROTONOSUPPORT:
        case WSAESOCKTNOSUPPORT:
        case WSAEPFNOSUPPORT:
        case WSAENOPROTOOPT:      return PROVEN_SYS_NET_UNSUPPORTED;
        case WSAEACCES:           return PROVEN_SYS_NET_DENIED;
        case WSAEMSGSIZE:         return PROVEN_SYS_NET_TOO_BIG;
        case WSAEMFILE:
        case WSAENOBUFS:
        case WSA_NOT_ENOUGH_MEMORY: return PROVEN_SYS_NET_LIMIT;
        default:                  return PROVEN_SYS_NET_ERROR;
    }
}

static bool net_interrupted(int e) { return e == WSAEINTR; }

proven_native_socket_t native_open(int af, int type) {
    proven_native_socket_t s = WSASocketW(af, type, 0, NULL, 0, WSA_FLAG_OVERLAPPED | WSA_FLAG_NO_HANDLE_INHERIT);
    if (s == INVALID_SOCKET) return s;
    u_long on = 1;
    if (ioctlsocket(s, FIONBIO, &on) != 0) { closesocket(s); return INVALID_SOCKET; }
    return s;
}

/* An accepted socket does not reliably inherit either property. */
bool native_prepare_accepted(proven_native_socket_t s) {
    u_long on = 1;
    /* Nor anything else of the listener's but one thing: a WSAEventSelect of the listener's (a
     * selector's notice) carries over to it, and is dropped here. */
    (void)WSAEventSelect(s, NULL, 0);
    if (ioctlsocket(s, FIONBIO, &on) != 0) return false;
    SetHandleInformation((HANDLE)s, HANDLE_FLAG_INHERIT, 0);
    return true;
}

static void native_listener_options(proven_native_socket_t s) {
    /* Not SO_REUSEADDR: on Windows that lets another process bind the same port and take the
     * connections. Exclusive use is the option that means what SO_REUSEADDR means elsewhere. */
    BOOL on = TRUE;
    (void)setsockopt(s, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, (const char *)&on, sizeof on);
}

static void native_datagram_options(proven_native_socket_t s) {
    /* Without this, a datagram sent to a port nobody listens on makes a LATER receive on this
     * socket fail with a connection reset - an error about some other packet. */
    BOOL off = FALSE;
    DWORD returned = 0;
    (void)WSAIoctl(s, SIO_UDP_CONNRESET, &off, sizeof off, NULL, 0, &returned, NULL, NULL);
}

#define NATIVE_SEND_FLAGS 0
#define NATIVE_SHUT_WR SD_SEND
#define NATIVE_POLL_IN POLLRDNORM
#define NATIVE_POLL_OUT POLLWRNORM

#else
/* ============================================================================
 * POSIX sockets
 * ========================================================================== */
bool net_ready(void) { return true; }
static int net_last_error(void) { return errno; }

proven_sys_net_result_t net_reason(int e) {
    switch (e) {
        case EAGAIN:
#if defined(EWOULDBLOCK) && EWOULDBLOCK != EAGAIN
        case EWOULDBLOCK:
#endif
                             return PROVEN_SYS_NET_WOULD_BLOCK;
        case EINPROGRESS:
        case EALREADY:       return PROVEN_SYS_NET_IN_PROGRESS;
        case ECONNREFUSED:   return PROVEN_SYS_NET_REFUSED;
        case ECONNRESET:
        case ECONNABORTED:
        case EPIPE:          return PROVEN_SYS_NET_RESET;
        case ETIMEDOUT:      return PROVEN_SYS_NET_TIMEOUT;
        case ENETUNREACH:
        case EHOSTUNREACH:
        case ENETDOWN:
#ifdef EHOSTDOWN
        case EHOSTDOWN:
#endif
                             return PROVEN_SYS_NET_UNREACHABLE;
        case EADDRINUSE:     return PROVEN_SYS_NET_ADDR_IN_USE;
        case EADDRNOTAVAIL:  return PROVEN_SYS_NET_ADDR_INVALID;
        case EAFNOSUPPORT:
        case EPROTONOSUPPORT:
#ifdef ESOCKTNOSUPPORT
        case ESOCKTNOSUPPORT:
#endif
        case ENOPROTOOPT:    return PROVEN_SYS_NET_UNSUPPORTED;
        case EACCES:
        case EPERM:          return PROVEN_SYS_NET_DENIED;
        case ENOENT:
        case ENOTDIR:
#ifdef ENODEV
        case ENODEV:
#endif
                             return PROVEN_SYS_NET_NOT_FOUND;
        case EMSGSIZE:       return PROVEN_SYS_NET_TOO_BIG;
        case EMFILE:
        case ENFILE:
        case ENOBUFS:
        case ENOMEM:         return PROVEN_SYS_NET_LIMIT;
        default:             return PROVEN_SYS_NET_ERROR;
    }
}

static bool net_interrupted(int e) { return e == EINTR; }

/* Linux makes a socket non-blocking and close-on-exec in the call that creates it; elsewhere
 * the two flags are set right after. */
#if !defined(__linux__)
static bool native_set_flags(proven_native_socket_t s) {
    int fl = fcntl(s, F_GETFL, 0);
    if (fl < 0 || fcntl(s, F_SETFL, fl | O_NONBLOCK) != 0) return false;
    int fd_flags = fcntl(s, F_GETFD, 0);
    if (fd_flags < 0 || fcntl(s, F_SETFD, fd_flags | FD_CLOEXEC) != 0) return false;
#ifdef SO_NOSIGPIPE
    int on = 1;
    (void)setsockopt(s, SOL_SOCKET, SO_NOSIGPIPE, &on, sizeof on);
#endif
    return true;
}
#endif

proven_native_socket_t native_open(int af, int type) {
#if defined(__linux__)
    proven_native_socket_t s = socket(af, type | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    if (s < 0) return s;
#ifdef SO_NOSIGPIPE
    int on = 1;
    (void)setsockopt(s, SOL_SOCKET, SO_NOSIGPIPE, &on, sizeof on);
#endif
    return s;
#else
    proven_native_socket_t s = socket(af, type, 0);
    if (s < 0) return s;
    if (!native_set_flags(s)) { close(s); return -1; }
    return s;
#endif
}

bool native_prepare_accepted(proven_native_socket_t s) {
#if defined(__linux__)
    (void)s;
    return true;            /* accept4 already set both flags */
#else
    return native_set_flags(s);
#endif
}

static void native_listener_options(proven_native_socket_t s) {
    /* A restarted server may bind while connections of the previous run are still in TIME_WAIT. */
    int on = 1;
    (void)setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &on, sizeof on);
}

static void native_datagram_options(proven_native_socket_t s) { (void)s; }

#ifdef MSG_NOSIGNAL
#define NATIVE_SEND_FLAGS MSG_NOSIGNAL
#else
#define NATIVE_SEND_FLAGS 0   /* SO_NOSIGPIPE was set when the socket was made */
#endif
#define NATIVE_SHUT_WR SHUT_WR
#define NATIVE_POLL_IN POLLIN
#define NATIVE_POLL_OUT POLLOUT

#endif

/* ============================================================================
 * Shared by both
 * ========================================================================== */

proven_sys_net_result_t net_fail(void) {
    return net_reason(net_last_error());
}

int native_family(proven_sys_net_family_t family) {
    switch (family) {
        case PROVEN_SYS_NET_FAMILY_IPV4: return AF_INET;
        case PROVEN_SYS_NET_FAMILY_IPV6: return AF_INET6;
        case PROVEN_SYS_NET_FAMILY_UNIX: return AF_UNIX;
        default: return -1;
    }
}

/* Build the native address. Returns its length, or 0 when the address cannot be expressed. */
proven_native_len_t to_native(const proven_sys_net_addr_t *a, struct sockaddr_storage *out) {
    memset(out, 0, sizeof *out);
    if (a->family == PROVEN_SYS_NET_FAMILY_IPV4) {
        struct sockaddr_in *in = (struct sockaddr_in *)out;
        in->sin_family = AF_INET;
        in->sin_port = htons(a->port);
        memcpy(&in->sin_addr, a->ip, 4);
        return (proven_native_len_t)sizeof *in;
    }
    if (a->family == PROVEN_SYS_NET_FAMILY_IPV6) {
        struct sockaddr_in6 *in6 = (struct sockaddr_in6 *)out;
        in6->sin6_family = AF_INET6;
        in6->sin6_port = htons(a->port);
        memcpy(&in6->sin6_addr, a->ip, 16);
        in6->sin6_scope_id = a->scope_id;
        return (proven_native_len_t)sizeof *in6;
    }
    if (a->family == PROVEN_SYS_NET_FAMILY_UNIX) {
        struct sockaddr_un *un = (struct sockaddr_un *)out;
        if (a->path_len == 0 || a->path_len >= sizeof un->sun_path) return 0;
        un->sun_family = AF_UNIX;
        memcpy(un->sun_path, a->path, a->path_len);
        un->sun_path[a->path_len] = '\0';
        return (proven_native_len_t)sizeof *un;
    }
    return 0;
}

void from_native(const struct sockaddr_storage *in, proven_native_len_t len, proven_sys_net_addr_t *out) {
    memset(out, 0, sizeof *out);
    if (in->ss_family == AF_INET) {
        const struct sockaddr_in *v4 = (const struct sockaddr_in *)in;
        out->family = PROVEN_SYS_NET_FAMILY_IPV4;
        out->port = ntohs(v4->sin_port);
        memcpy(out->ip, &v4->sin_addr, 4);
    } else if (in->ss_family == AF_INET6) {
        const struct sockaddr_in6 *v6 = (const struct sockaddr_in6 *)in;
        out->family = PROVEN_SYS_NET_FAMILY_IPV6;
        out->port = ntohs(v6->sin6_port);
        memcpy(out->ip, &v6->sin6_addr, 16);
        out->scope_id = (proven_u32)v6->sin6_scope_id;
    } else if (in->ss_family == AF_UNIX) {
        /* The peer of a Unix-domain connection is usually unnamed: the family is known and the
         * path is empty. The length the OS reported says how much of sun_path is meaningful. */
        const struct sockaddr_un *un = (const struct sockaddr_un *)in;
        out->family = PROVEN_SYS_NET_FAMILY_UNIX;
        proven_size_t head = (proven_size_t)((const char *)un->sun_path - (const char *)un);
        proven_size_t avail = (proven_size_t)len > head ? (proven_size_t)len - head : 0;
        if (avail > sizeof un->sun_path) avail = sizeof un->sun_path;
        proven_size_t n = 0;
        while (n < avail && n < PROVEN_SYS_NET_UNIX_PATH_MAX && un->sun_path[n] != '\0') n++;
        memcpy(out->path, un->sun_path, n);
        out->path[n] = '\0';
        out->path_len = (proven_u8)n;
    }
}

static proven_sys_net_result_t open_bound(const proven_sys_net_addr_t *addr, int type, bool shared, bool reuse_addr, proven_native_socket_t *out) {
    if (!net_ready()) return PROVEN_SYS_NET_ERROR;
    int af = native_family(addr->family);
    struct sockaddr_storage ss;
    proven_native_len_t len = to_native(addr, &ss);
    if (af < 0 || len == 0) return PROVEN_SYS_NET_ADDR_INVALID;

    proven_native_socket_t s = native_open(af, type);
    if (s == NATIVE_INVALID) return net_fail();
    if (af == AF_INET6) {
        int on = 1;
        (void)setsockopt(s, IPPROTO_IPV6, IPV6_V6ONLY, (const char *)&on, sizeof on);
    }
    if (type == SOCK_STREAM && af != AF_UNIX) native_listener_options(s);
    if (type == SOCK_DGRAM) native_datagram_options(s);
    if (reuse_addr) {
        int on = 1;
        if (setsockopt(s, SOL_SOCKET, SO_REUSEADDR, (const char *)&on, (proven_native_len_t)sizeof on) != 0) {
            proven_sys_net_result_t r = net_fail();
            native_close(s);
            return r;
        }
#if !defined(__linux__) && !defined(_WIN32) && !defined(_WIN64) && defined(SO_REUSEPORT)
        if (setsockopt(s, SOL_SOCKET, SO_REUSEPORT, (const char *)&on, (proven_native_len_t)sizeof on) != 0) {
            proven_sys_net_result_t r = net_fail();
            native_close(s);
            return r;
        }
#endif
    }
#if defined(__linux__) && defined(SO_REUSEPORT)
    if (shared) {
        int on = 1;
        if (setsockopt(s, SOL_SOCKET, SO_REUSEPORT, &on, sizeof on) != 0) {
            native_close(s);
            return PROVEN_SYS_NET_UNSUPPORTED;
        }
    }
#else
    if (shared) {
        native_close(s);
        return PROVEN_SYS_NET_UNSUPPORTED;
    }
#endif

    if (bind(s, (const struct sockaddr *)&ss, len) != 0) {
        proven_sys_net_result_t r = net_fail();
#if defined(_WIN32) || defined(_WIN64)
        /* A port another socket holds exclusively is reported as "access denied" here, and
         * Windows has no privileged ports for that to be confused with. */
        if (r == PROVEN_SYS_NET_DENIED && af != AF_UNIX) r = PROVEN_SYS_NET_ADDR_IN_USE;
#endif
        native_close(s);
        return r;
    }
    *out = s;
    return PROVEN_SYS_NET_OK;
}

static proven_sys_net_result_t open_listener(const proven_sys_net_addr_t *addr, int backlog, bool shared,
                                            proven_sys_socket_t *out) {
    proven_native_socket_t s = NATIVE_INVALID;
    proven_sys_net_result_t r = open_bound(addr, SOCK_STREAM, shared, false, &s);
    if (r != PROVEN_SYS_NET_OK) return r;
    if (listen(s, backlog > 0 ? backlog : SOMAXCONN) != 0) {
        r = net_fail();
        native_close(s);
        return r;
    }
    *out = (proven_sys_socket_t)s;
    return PROVEN_SYS_NET_OK;
}

static proven_sys_net_result_t open_datagram(const proven_sys_net_addr_t *addr, bool shared, bool reuse_addr,
                                            proven_sys_socket_t *out) {
    if (addr->family != PROVEN_SYS_NET_FAMILY_IPV4 && addr->family != PROVEN_SYS_NET_FAMILY_IPV6) {
        return PROVEN_SYS_NET_UNSUPPORTED;
    }
    proven_native_socket_t s = NATIVE_INVALID;
    proven_sys_net_result_t r = open_bound(addr, SOCK_DGRAM, shared, reuse_addr, &s);
    if (r != PROVEN_SYS_NET_OK) return r;
    *out = (proven_sys_socket_t)s;
    return PROVEN_SYS_NET_OK;
}

proven_sys_net_result_t proven_sys_net_open_listener(const proven_sys_net_addr_t *addr, int backlog,
                                                     proven_sys_socket_t *out) {
    return open_listener(addr, backlog, false, out);
}

proven_sys_net_result_t proven_sys_net_open_datagram(const proven_sys_net_addr_t *addr, proven_sys_socket_t *out) {
    return open_datagram(addr, false, false, out);
}

proven_sys_net_result_t proven_sys_net_open_datagram_ex(const proven_sys_net_addr_t *addr, bool reuse_addr,
                                                        proven_sys_socket_t *out) {
    return open_datagram(addr, false, reuse_addr, out);
}

proven_sys_net_result_t proven_sys_net_open_shared(const proven_sys_net_addr_t *addr, bool stream, int backlog,
                                                   proven_sys_socket_t *out) {
    return stream ? open_listener(addr, backlog, true, out) : open_datagram(addr, true, false, out);
}

proven_sys_net_result_t proven_sys_net_udp_steer(proven_sys_socket_t sock, proven_u32 n) {
#if defined(__linux__) && defined(SO_ATTACH_REUSEPORT_CBPF)
    if (n < 1 || n > 255) return PROVEN_SYS_NET_ADDR_INVALID;
    /* The socket's index in the group: the destination connection ID's first byte modulo n -
     * byte 6 of a long header (after the type, the version and the ID's length), byte 1 of a
     * short one. Seen from the UDP payload; a datagram too short to load from ends the program
     * with 0, the first socket. */
    struct sock_filter f[] = {
        BPF_STMT(BPF_LD | BPF_B | BPF_ABS, 0),
        BPF_JUMP(BPF_JMP | BPF_JSET | BPF_K, 0x80, 0, 2),
        BPF_STMT(BPF_LD | BPF_B | BPF_ABS, 6),
        BPF_JUMP(BPF_JMP | BPF_JA, 1, 0, 0),
        BPF_STMT(BPF_LD | BPF_B | BPF_ABS, 1),
        BPF_STMT(BPF_ALU | BPF_MOD | BPF_K, n),
        BPF_STMT(BPF_RET | BPF_A, 0),
    };
    struct sock_fprog prog = { .len = (unsigned short)(sizeof f / sizeof f[0]), .filter = f };
    return setsockopt((proven_native_socket_t)sock, SOL_SOCKET, SO_ATTACH_REUSEPORT_CBPF, &prog, (socklen_t)sizeof prog) == 0
        ? PROVEN_SYS_NET_OK : PROVEN_SYS_NET_UNSUPPORTED;
#else
    (void)sock; (void)n;
    return PROVEN_SYS_NET_UNSUPPORTED;
#endif
}

proven_sys_net_result_t proven_sys_net_connect_start(const proven_sys_net_addr_t *addr, proven_sys_socket_t *out) {
    if (!net_ready()) return PROVEN_SYS_NET_ERROR;
    int af = native_family(addr->family);
    struct sockaddr_storage ss;
    proven_native_len_t len = to_native(addr, &ss);
    if (af < 0 || len == 0) return PROVEN_SYS_NET_ADDR_INVALID;

    proven_native_socket_t s = native_open(af, SOCK_STREAM);
    if (s == NATIVE_INVALID) return net_fail();

    for (;;) {
        if (connect(s, (const struct sockaddr *)&ss, len) == 0) {
            *out = (proven_sys_socket_t)s;
            return PROVEN_SYS_NET_OK;
        }
        int e = net_last_error();
        if (net_interrupted(e)) continue;
        proven_sys_net_result_t r = net_reason(e);
        /* A non-blocking connect that has merely started says "would block" on Windows and
         * "in progress" on POSIX. A Unix-domain connect to a full backlog says "would block"
         * on Linux and means the same thing to the caller: not connected, try again later. */
        if (r == PROVEN_SYS_NET_WOULD_BLOCK || r == PROVEN_SYS_NET_IN_PROGRESS) {
            *out = (proven_sys_socket_t)s;
            return PROVEN_SYS_NET_IN_PROGRESS;
        }
        native_close(s);
#if defined(_WIN32) || defined(_WIN64)
        /* Winsock answers a Unix-domain connect to a path that does not exist the way it
         * answers one that nobody listens on. POSIX tells the two apart, and a caller needs to:
         * one means "start the server", the other "the server is not accepting". */
        if (af == AF_UNIX) {
            WCHAR wide[PROVEN_SYS_NET_UNIX_PATH_MAX + 1];
            int n = MultiByteToWideChar(CP_UTF8, 0, addr->path, (int)addr->path_len, wide, PROVEN_SYS_NET_UNIX_PATH_MAX);
            if (n > 0) {
                wide[n] = 0;
                if (GetFileAttributesW(wide) == INVALID_FILE_ATTRIBUTES) {
                    DWORD fe = GetLastError();
                    if (fe == ERROR_FILE_NOT_FOUND || fe == ERROR_PATH_NOT_FOUND) return PROVEN_SYS_NET_NOT_FOUND;
                }
            }
        }
#endif
        return r;
    }
}

proven_sys_net_result_t proven_sys_net_pair(proven_sys_socket_t *a, proven_sys_socket_t *b) {
    if (!net_ready()) return PROVEN_SYS_NET_ERROR;
#if defined(_WIN32) || defined(_WIN64)
    /* No socketpair here: listen on a loopback port the system chooses, connect to it, and
     * accept. The listener exists for a moment; the accepted socket is checked to be the one
     * that connected, so that another local process racing for that port cannot end up as one
     * end of the pair. */
    proven_native_socket_t listener = native_open(AF_INET, SOCK_STREAM);
    if (listener == NATIVE_INVALID) return net_fail();
    struct sockaddr_in addr;
    memset(&addr, 0, sizeof addr);
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    proven_native_len_t len = (proven_native_len_t)sizeof addr;
    proven_native_socket_t client = NATIVE_INVALID, server = NATIVE_INVALID;
    proven_sys_net_result_t r = PROVEN_SYS_NET_ERROR;
    if (bind(listener, (const struct sockaddr *)&addr, len) != 0 || listen(listener, 1) != 0 ||
        getsockname(listener, (struct sockaddr *)&addr, &len) != 0) { r = net_fail(); goto done; }
    client = native_open(AF_INET, SOCK_STREAM);
    if (client == NATIVE_INVALID) { r = net_fail(); goto done; }
    if (connect(client, (const struct sockaddr *)&addr, len) != 0) {
        proven_sys_net_result_t cr = net_fail();
        if (cr != PROVEN_SYS_NET_WOULD_BLOCK && cr != PROVEN_SYS_NET_IN_PROGRESS) { r = cr; goto done; }
    }
    for (int tries = 0; tries < 200 && server == NATIVE_INVALID; ++tries) {
        struct sockaddr_in from;
        proven_native_len_t fl = (proven_native_len_t)sizeof from;
        proven_native_socket_t s = accept(listener, (struct sockaddr *)&from, &fl);
        if (s == NATIVE_INVALID) {
            if (net_reason(net_last_error()) != PROVEN_SYS_NET_WOULD_BLOCK) { r = net_fail(); goto done; }
            Sleep(5);
            continue;
        }
        struct sockaddr_in mine;
        proven_native_len_t ml = (proven_native_len_t)sizeof mine;
        if (getsockname(client, (struct sockaddr *)&mine, &ml) == 0 && mine.sin_port == from.sin_port &&
            from.sin_addr.s_addr == htonl(INADDR_LOOPBACK)) {
            server = s;
        } else {
            closesocket(s);                     /* somebody else's connection */
        }
    }
    if (server == NATIVE_INVALID) { r = PROVEN_SYS_NET_TIMEOUT; goto done; }
    if (!native_prepare_accepted(server)) { r = PROVEN_SYS_NET_ERROR; goto done; }
    closesocket(listener);
    *a = (proven_sys_socket_t)client;
    *b = (proven_sys_socket_t)server;
    return PROVEN_SYS_NET_OK;
done:
    if (listener != NATIVE_INVALID) closesocket(listener);
    if (client != NATIVE_INVALID) closesocket(client);
    if (server != NATIVE_INVALID) closesocket(server);
    return r;
#else
    int fds[2];
#if defined(__linux__)
    if (socketpair(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0, fds) != 0) return net_fail();
#else
    if (socketpair(AF_UNIX, SOCK_STREAM, 0, fds) != 0) return net_fail();
    if (!native_set_flags(fds[0]) || !native_set_flags(fds[1])) { close(fds[0]); close(fds[1]); return PROVEN_SYS_NET_ERROR; }
#endif
    *a = (proven_sys_socket_t)fds[0];
    *b = (proven_sys_socket_t)fds[1];
    return PROVEN_SYS_NET_OK;
#endif
}

#if defined(_WIN32) || defined(_WIN64)
/* Whether the socket is connected. Not by getpeername: for a connect that is under way it succeeds, and in
 * the time after one it can wait for a timer tick, as SO_ERROR can. SO_CONNECT_TIME does neither. A provider
 * that does not know it is asked the other way. */
bool native_connected(proven_sys_socket_t sock) {
    DWORD seconds = 0;
    int len = (int)sizeof seconds;
    if (getsockopt((SOCKET)sock, SOL_SOCKET, SO_CONNECT_TIME, (char *)&seconds, &len) == 0) return seconds != 0xFFFFFFFFu;
    struct sockaddr_storage ss;
    int sl = (int)sizeof ss;
    return getpeername((SOCKET)sock, (struct sockaddr *)&ss, &sl) == 0;
}
#endif

proven_sys_net_result_t proven_sys_net_connect_result(proven_sys_socket_t sock) {
#if defined(_WIN32) || defined(_WIN64)
    if (native_connected(sock)) return PROVEN_SYS_NET_OK;
#endif
    int err = 0;
    proven_native_len_t len = (proven_native_len_t)sizeof err;
    if (getsockopt((proven_native_socket_t)sock, SOL_SOCKET, SO_ERROR, (char *)&err, &len) != 0) return net_fail();
    if (err != 0) return net_reason(err);
#if defined(_WIN32) || defined(_WIN64)
    return native_connected(sock) ? PROVEN_SYS_NET_OK : PROVEN_SYS_NET_IN_PROGRESS;
#else
    /* No error recorded and yet not connected happens when the wait woke for another reason:
     * the peer address is the test that cannot be fooled. */
    struct sockaddr_storage ss;
    proven_native_len_t sl = (proven_native_len_t)sizeof ss;
    if (getpeername((proven_native_socket_t)sock, (struct sockaddr *)&ss, &sl) != 0) return PROVEN_SYS_NET_IN_PROGRESS;
    return PROVEN_SYS_NET_OK;
#endif
}

proven_sys_net_result_t proven_sys_net_accept(proven_sys_socket_t listener, proven_sys_socket_t *out,
                                              proven_sys_net_addr_t *peer) {
    for (;;) {
        struct sockaddr_storage ss;
        proven_native_len_t len = (proven_native_len_t)sizeof ss;
#if defined(__linux__)
        proven_native_socket_t s = accept4((proven_native_socket_t)listener, (struct sockaddr *)&ss, &len,
                                    SOCK_NONBLOCK | SOCK_CLOEXEC);
#else
        proven_native_socket_t s = accept((proven_native_socket_t)listener, (struct sockaddr *)&ss, &len);
#endif
        if (s == NATIVE_INVALID) {
            int e = net_last_error();
            if (net_interrupted(e)) continue;
            proven_sys_net_result_t r = net_reason(e);
            /* A connection that was reset while it waited in the backlog is not a failure of
             * the listener: skip it and take the next one. */
            if (r == PROVEN_SYS_NET_RESET) continue;
            return r;
        }
        if (!native_prepare_accepted(s)) {
            native_close(s);
            return PROVEN_SYS_NET_ERROR;
        }
        if (peer) from_native(&ss, len, peer);
        *out = (proven_sys_socket_t)s;
        return PROVEN_SYS_NET_OK;
    }
}

/* How much one send may offer. Winsock accepts a buffer of any size in one non-blocking send
 * and queues all of it, whatever SO_SNDBUF says - so a 48 MiB write to a peer that reads
 * nothing "succeeds", and neither a deadline nor back-pressure ever comes into play. Offered in
 * pieces of this size, the socket refuses once its buffer is full, as it does everywhere else. */
static int clamp_send(proven_size_t n) {
#if defined(_WIN32) || defined(_WIN64)
    return n > 65536u ? 65536 : (int)n;
#else
    return clamp_len(n);
#endif
}

proven_sys_net_result_t proven_sys_net_recv(proven_sys_socket_t sock, void *buf, proven_size_t cap,
                                            proven_size_t *received) {
    *received = 0;
    if (cap == 0) return PROVEN_SYS_NET_OK;
    for (;;) {
#if defined(_WIN32) || defined(_WIN64)
        int n = recv((proven_native_socket_t)sock, (char *)buf, clamp_len(cap), 0);
#else
        ssize_t n = recv((proven_native_socket_t)sock, buf, (size_t)clamp_len(cap), 0);
#endif
        if (n > 0) { *received = (proven_size_t)n; return PROVEN_SYS_NET_OK; }
        if (n == 0) return PROVEN_SYS_NET_EOF;
        int e = net_last_error();
        if (net_interrupted(e)) continue;
        return net_reason(e);
    }
}

proven_sys_net_result_t proven_sys_net_send(proven_sys_socket_t sock, const void *buf, proven_size_t len,
                                            proven_size_t *sent) {
    *sent = 0;
    if (len == 0) return PROVEN_SYS_NET_OK;
    for (;;) {
#if defined(_WIN32) || defined(_WIN64)
        int n = send((proven_native_socket_t)sock, (const char *)buf, clamp_send(len), NATIVE_SEND_FLAGS);
#else
        ssize_t n = send((proven_native_socket_t)sock, buf, (size_t)clamp_send(len), NATIVE_SEND_FLAGS);
#endif
        if (n >= 0) { *sent = (proven_size_t)n; return PROVEN_SYS_NET_OK; }
        int e = net_last_error();
        if (net_interrupted(e)) continue;
        return net_reason(e);
    }
}

/* Several buffers in one call, in order: writev's sendmsg on POSIX (with the same no-SIGPIPE
 * flag as send), WSASend on Windows. Offered up to PROVEN_SYS_NET_SEND_VEC_MAX buffers and, as
 * clamp_send says, at most 64 KiB in all on Windows. */
proven_sys_net_result_t proven_sys_net_send_vec(proven_sys_socket_t sock, const proven_sys_net_vec_t *vec, proven_size_t count,
                                                proven_size_t *sent) {
    *sent = 0;
    if (count > PROVEN_SYS_NET_SEND_VEC_MAX) count = PROVEN_SYS_NET_SEND_VEC_MAX;
    proven_size_t total = 0, used = 0;
#if defined(_WIN32) || defined(_WIN64)
    WSABUF bufs[PROVEN_SYS_NET_SEND_VEC_MAX];
    for (; used < count && total < 65536u; ++used) {
        proven_size_t n = vec[used].len;
        if (n > 65536u - total) n = 65536u - total;
        bufs[used].buf = (char *)vec[used].ptr;
        bufs[used].len = (ULONG)n;
        total += n;
    }
    if (total == 0) return PROVEN_SYS_NET_OK;
    for (;;) {
        DWORD n = 0;
        if (WSASend((proven_native_socket_t)sock, bufs, (DWORD)used, &n, 0, NULL, NULL) == 0) { *sent = (proven_size_t)n; return PROVEN_SYS_NET_OK; }
        int e = net_last_error();
        if (net_interrupted(e)) continue;
        return net_reason(e);
    }
#else
    struct iovec iov[PROVEN_SYS_NET_SEND_VEC_MAX];
    for (; used < count && total < 0x40000000u; ++used) {
        proven_size_t n = vec[used].len;
        if (n > 0x40000000u - total) n = 0x40000000u - total;
        iov[used].iov_base = (void *)vec[used].ptr;
        iov[used].iov_len = (size_t)n;
        total += n;
    }
    if (total == 0) return PROVEN_SYS_NET_OK;
    struct msghdr msg;
    memset(&msg, 0, sizeof msg);
    msg.msg_iov = iov;
    msg.msg_iovlen = (typeof(msg.msg_iovlen))used;
    for (;;) {
        ssize_t n = sendmsg((proven_native_socket_t)sock, &msg, NATIVE_SEND_FLAGS);
        if (n >= 0) { *sent = (proven_size_t)n; return PROVEN_SYS_NET_OK; }
        int e = net_last_error();
        if (net_interrupted(e)) continue;
        return net_reason(e);
    }
#endif
}

proven_sys_net_result_t proven_sys_net_recv_from(proven_sys_socket_t sock, void *buf, proven_size_t cap,
                                                 proven_size_t *received, proven_sys_net_addr_t *from) {
    *received = 0;
    for (;;) {
        struct sockaddr_storage ss;
        memset(&ss, 0, sizeof ss);
#if defined(_WIN32) || defined(_WIN64)
        proven_native_len_t sl = (proven_native_len_t)sizeof ss;
        int n = recvfrom((proven_native_socket_t)sock, (char *)buf, clamp_len(cap), 0, (struct sockaddr *)&ss, &sl);
        if (n >= 0) {
            *received = (proven_size_t)n;
            if (from) from_native(&ss, sl, from);
            return PROVEN_SYS_NET_OK;
        }
        int e = net_last_error();
        if (e == WSAEMSGSIZE) {
            /* The buffer was filled and the rest of the datagram discarded. */
            *received = (proven_size_t)clamp_len(cap);
            if (from) from_native(&ss, sl, from);
            return PROVEN_SYS_NET_TRUNCATED;
        }
#else
        /* recvmsg, not recvfrom: only msg_flags says the datagram was cut. */
        struct iovec iov = { .iov_base = buf, .iov_len = (size_t)clamp_len(cap) };
        struct msghdr msg;
        memset(&msg, 0, sizeof msg);
        msg.msg_name = &ss;
        msg.msg_namelen = (socklen_t)sizeof ss;
        msg.msg_iov = &iov;
        msg.msg_iovlen = 1;
        ssize_t n = recvmsg((proven_native_socket_t)sock, &msg, 0);
        if (n >= 0) {
            *received = (proven_size_t)n;
            if (from) from_native(&ss, msg.msg_namelen, from);
            return (msg.msg_flags & MSG_TRUNC) ? PROVEN_SYS_NET_TRUNCATED : PROVEN_SYS_NET_OK;
        }
        int e = net_last_error();
#endif
        if (net_interrupted(e)) continue;
        return net_reason(e);
    }
}

proven_sys_net_result_t proven_sys_net_send_to(proven_sys_socket_t sock, const void *buf, proven_size_t len,
                                               const proven_sys_net_addr_t *to) {
    struct sockaddr_storage ss;
    proven_native_len_t sl = to_native(to, &ss);
    if (sl == 0) return PROVEN_SYS_NET_ADDR_INVALID;
    if (len > 0x40000000u) return PROVEN_SYS_NET_TOO_BIG;
    for (;;) {
#if defined(_WIN32) || defined(_WIN64)
        int n = sendto((proven_native_socket_t)sock, (const char *)buf, (int)len, NATIVE_SEND_FLAGS,
                       (const struct sockaddr *)&ss, sl);
#else
        ssize_t n = sendto((proven_native_socket_t)sock, buf, len, NATIVE_SEND_FLAGS,
                           (const struct sockaddr *)&ss, sl);
#endif
        if (n >= 0) return (proven_size_t)n == len ? PROVEN_SYS_NET_OK : PROVEN_SYS_NET_ERROR;
        int e = net_last_error();
        if (net_interrupted(e)) continue;
        return net_reason(e);
    }
}

/* RFC-0018 S-3: batched datagrams. Any thread may send first, so the process-wide flags are
 * atomic (relaxed: each is a hint that a later call reads again). */
static atomic_bool g_segments_off;      /* the test switch */

bool net_segments_off(void) { return atomic_load_explicit(&g_segments_off, memory_order_relaxed); }

#if defined(__linux__) && defined(UDP_SEGMENT)
static atomic_bool g_gso_refused;       /* this kernel has no GSO for UDP: not asked again */
static atomic_bool g_gso_probed;        /* the option was asked for once */
static atomic_bool g_gso_worked;        /* a GSO send has succeeded in this process */

/* A kernel before 4.18 has no UDP_SEGMENT and skips the control message without an error: every
 * batch would leave as one large datagram. Asking for the socket option (0: no default size)
 * tells such a kernel apart - ENOPROTOOPT - before the first batch. */
static void gso_probe(proven_sys_socket_t sock) {
    if (atomic_load_explicit(&g_gso_probed, memory_order_relaxed)) return;
    const int zero = 0;
    if (setsockopt((proven_native_socket_t)sock, IPPROTO_UDP, UDP_SEGMENT, &zero, (socklen_t)sizeof zero) != 0 && errno == ENOPROTOOPT)
        atomic_store_explicit(&g_gso_refused, true, memory_order_relaxed);
    atomic_store_explicit(&g_gso_probed, true, memory_order_relaxed);
}
#elif defined(__linux__)
static atomic_bool g_gso_refused, g_gso_worked;   /* headers without UDP_SEGMENT: never set */
#endif

#if defined(_WIN32) || defined(_WIN64)
static atomic_bool g_gso_refused;       /* this Windows has no USO: not asked again */
static atomic_bool g_gso_probed;
static atomic_bool g_gso_worked;

/* A Windows without USO might pass over the control message and send the batch as one large
 * datagram, as a Linux before 4.18 would: the socket option, asked for once (0: no default
 * size), tells it apart first. */
static void gso_probe(proven_sys_socket_t sock) {
    if (atomic_load_explicit(&g_gso_probed, memory_order_relaxed)) return;
    const DWORD zero = 0;
    if (setsockopt((proven_native_socket_t)sock, IPPROTO_UDP, UDP_SEND_MSG_SIZE, (const char *)&zero, (int)sizeof zero) != 0)
        atomic_store_explicit(&g_gso_refused, true, memory_order_relaxed);
    atomic_store_explicit(&g_gso_probed, true, memory_order_relaxed);
}

/* WSARecvMsg is reached through a pointer the provider hands out; fetched once, with the first
 * socket that asks. */
static INIT_ONCE g_recvmsg_once = INIT_ONCE_STATIC_INIT;
static LPFN_WSARECVMSG g_recvmsg;

static BOOL CALLBACK recvmsg_find(PINIT_ONCE once, PVOID param, PVOID *context) {
    (void)once; (void)context;
    GUID id = WSAID_WSARECVMSG;
    DWORD n = 0;
    if (WSAIoctl(*(const proven_native_socket_t *)param, SIO_GET_EXTENSION_FUNCTION_POINTER, &id, (DWORD)sizeof id, &g_recvmsg, (DWORD)sizeof g_recvmsg, &n, NULL, NULL) != 0)
        g_recvmsg = NULL;
    return TRUE;
}

LPFN_WSARECVMSG net_recvmsg(proven_native_socket_t s) {
    InitOnceExecuteOnce(&g_recvmsg_once, recvmsg_find, &s, NULL);
    return g_recvmsg;
}
#endif

void proven_sys_net_segments_off_for_test_(bool off) { atomic_store_explicit(&g_segments_off, off, memory_order_relaxed); }

static atomic_bool g_dscp_force_fallback;

void proven_sys_net_udp_dscp_fallback_for_test_(bool force) {
    atomic_store_explicit(&g_dscp_force_fallback, force, memory_order_relaxed);
}

proven_sys_net_result_t proven_sys_net_udp_set_broadcast(proven_sys_socket_t sock, bool on) {
#if defined(_WIN32) || defined(_WIN64)
    BOOL v = on ? TRUE : FALSE;
#else
    int v = on ? 1 : 0;
#endif
    return setsockopt((proven_native_socket_t)sock, SOL_SOCKET, SO_BROADCAST,
                      (const char *)&v, (proven_native_len_t)sizeof v) == 0
        ? PROVEN_SYS_NET_OK : net_fail();
}

proven_sys_net_result_t proven_sys_net_udp_multicast_group(proven_sys_socket_t sock, proven_sys_net_family_t family,
                                                           const proven_sys_net_addr_t *group, proven_u32 iface_index,
                                                           bool join) {
    struct group_req req;
    memset(&req, 0, sizeof req);
    req.gr_interface = iface_index;
    proven_sys_net_addr_t g = *group;
    g.port = 0;
    g.scope_id = 0;
    _Static_assert(sizeof(req.gr_group) >= sizeof(struct sockaddr_storage), "group_req.gr_group size");
    if (to_native(&g, &req.gr_group) == 0) return PROVEN_SYS_NET_ADDR_INVALID;
    const int level = family == PROVEN_SYS_NET_FAMILY_IPV6 ? IPPROTO_IPV6 : IPPROTO_IP;
    const int opt = join ? MCAST_JOIN_GROUP : MCAST_LEAVE_GROUP;
    return setsockopt((proven_native_socket_t)sock, level, opt,
                      (const char *)&req, (proven_native_len_t)sizeof req) == 0
        ? PROVEN_SYS_NET_OK : net_fail();
}

proven_sys_net_result_t proven_sys_net_udp_set_multicast_ttl(proven_sys_socket_t sock, proven_sys_net_family_t family,
                                                             proven_u8 ttl) {
    if (family == PROVEN_SYS_NET_FAMILY_IPV6) {
#if defined(_WIN32) || defined(_WIN64)
        DWORD v = (DWORD)ttl;
#else
        int v = (int)ttl;
#endif
        return setsockopt((proven_native_socket_t)sock, IPPROTO_IPV6, IPV6_MULTICAST_HOPS,
                          (const char *)&v, (proven_native_len_t)sizeof v) == 0
            ? PROVEN_SYS_NET_OK : net_fail();
    }
#if defined(_WIN32) || defined(_WIN64)
    DWORD v = (DWORD)ttl;
#elif defined(__linux__)
    int v = (int)ttl;
#else
    unsigned char v = ttl;
#endif
    return setsockopt((proven_native_socket_t)sock, IPPROTO_IP, IP_MULTICAST_TTL,
                      (const char *)&v, (proven_native_len_t)sizeof v) == 0
        ? PROVEN_SYS_NET_OK : net_fail();
}

proven_sys_net_result_t proven_sys_net_udp_set_multicast_loop(proven_sys_socket_t sock, proven_sys_net_family_t family,
                                                              bool on) {
    if (family == PROVEN_SYS_NET_FAMILY_IPV6) {
#if defined(_WIN32) || defined(_WIN64)
        DWORD v = on ? 1u : 0u;
#else
        unsigned int v = on ? 1u : 0u;
#endif
        return setsockopt((proven_native_socket_t)sock, IPPROTO_IPV6, IPV6_MULTICAST_LOOP,
                          (const char *)&v, (proven_native_len_t)sizeof v) == 0
            ? PROVEN_SYS_NET_OK : net_fail();
    }
#if defined(_WIN32) || defined(_WIN64)
    DWORD v = on ? 1u : 0u;
#elif defined(__linux__)
    int v = on ? 1 : 0;
#else
    unsigned char v = on ? 1u : 0u;
#endif
    return setsockopt((proven_native_socket_t)sock, IPPROTO_IP, IP_MULTICAST_LOOP,
                      (const char *)&v, (proven_native_len_t)sizeof v) == 0
        ? PROVEN_SYS_NET_OK : net_fail();
}

proven_sys_net_result_t proven_sys_net_udp_set_multicast_iface(proven_sys_socket_t sock, proven_sys_net_family_t family,
                                                               proven_u32 iface_index) {
    if (family == PROVEN_SYS_NET_FAMILY_IPV6) {
#if defined(_WIN32) || defined(_WIN64)
        DWORD idx = iface_index;
#else
        unsigned int idx = iface_index;
#endif
        return setsockopt((proven_native_socket_t)sock, IPPROTO_IPV6, IPV6_MULTICAST_IF,
                          (const char *)&idx, (proven_native_len_t)sizeof idx) == 0
            ? PROVEN_SYS_NET_OK : net_fail();
    }
#if defined(__linux__)
    struct ip_mreqn m;
    memset(&m, 0, sizeof m);
    m.imr_ifindex = (int)iface_index;
    return setsockopt((proven_native_socket_t)sock, IPPROTO_IP, IP_MULTICAST_IF,
                      &m, (socklen_t)sizeof m) == 0
        ? PROVEN_SYS_NET_OK : net_fail();
#elif defined(_WIN32) || defined(_WIN64)
    /* Windows takes an interface index in network byte order (0.0.0.x). */
    DWORD idx = htonl(iface_index);
    return setsockopt((proven_native_socket_t)sock, IPPROTO_IP, IP_MULTICAST_IF,
                      (const char *)&idx, (int)sizeof idx) == 0
        ? PROVEN_SYS_NET_OK : net_fail();
#else
    struct in_addr addr;
    memset(&addr, 0, sizeof addr);
    if (iface_index != 0) {
        char ifname[IF_NAMESIZE];
        if (!if_indextoname(iface_index, ifname)) return PROVEN_SYS_NET_NOT_FOUND;
        struct ifaddrs *list = NULL;
        if (getifaddrs(&list) != 0) return net_fail();
        bool found = false;
        for (struct ifaddrs *it = list; it; it = it->ifa_next) {
            if (!it->ifa_name || !it->ifa_addr || it->ifa_addr->sa_family != AF_INET) continue;
            if (strcmp(it->ifa_name, ifname) == 0) {
                addr = ((const struct sockaddr_in *)it->ifa_addr)->sin_addr;
                found = true;
                break;
            }
        }
        freeifaddrs(list);
        if (!found) return PROVEN_SYS_NET_NOT_FOUND;
    }
    return setsockopt((proven_native_socket_t)sock, IPPROTO_IP, IP_MULTICAST_IF,
                      &addr, (socklen_t)sizeof addr) == 0
        ? PROVEN_SYS_NET_OK : net_fail();
#endif
}

proven_sys_net_result_t proven_sys_net_udp_set_buffers(proven_sys_socket_t sock, proven_size_t send, proven_size_t recv,
                                                       proven_size_t *got_send, proven_size_t *got_recv) {
    if (got_send) *got_send = 0;
    if (got_recv) *got_recv = 0;
    if (send > (proven_size_t)INT_MAX || recv > (proven_size_t)INT_MAX) return PROVEN_SYS_NET_ADDR_INVALID;
    proven_native_socket_t ns = (proven_native_socket_t)sock;
    if (send > 0) {
        int v = (int)send;
        if (setsockopt(ns, SOL_SOCKET, SO_SNDBUF, (const char *)&v, (proven_native_len_t)sizeof v) != 0) return net_fail();
    }
    if (recv > 0) {
        int v = (int)recv;
        if (setsockopt(ns, SOL_SOCKET, SO_RCVBUF, (const char *)&v, (proven_native_len_t)sizeof v) != 0) return net_fail();
    }
    if (got_send) {
        int v = 0;
        proven_native_len_t len = (proven_native_len_t)sizeof v;
        if (getsockopt(ns, SOL_SOCKET, SO_SNDBUF, (char *)&v, &len) != 0) return net_fail();
        *got_send = v > 0 ? (proven_size_t)v : 0;
    }
    if (got_recv) {
        int v = 0;
        proven_native_len_t len = (proven_native_len_t)sizeof v;
        if (getsockopt(ns, SOL_SOCKET, SO_RCVBUF, (char *)&v, &len) != 0) return net_fail();
        *got_recv = v > 0 ? (proven_size_t)v : 0;
    }
    return PROVEN_SYS_NET_OK;
}

proven_sys_net_result_t proven_sys_net_udp_set_dscp_posix(proven_sys_socket_t sock, proven_sys_net_family_t family,
                                                          proven_u8 dscp, proven_u8 *got) {
    if (got) *got = 0;
#if defined(_WIN32) || defined(_WIN64)
    (void)sock; (void)family; (void)dscp;
    return PROVEN_SYS_NET_UNSUPPORTED;
#else
    const int level = family == PROVEN_SYS_NET_FAMILY_IPV6 ? IPPROTO_IPV6 : IPPROTO_IP;
    const int opt = family == PROVEN_SYS_NET_FAMILY_IPV6 ? IPV6_TCLASS : IP_TOS;
    int cur = 0;
    socklen_t len = (socklen_t)sizeof cur;
    int ecn = 0;
    if (getsockopt((proven_native_socket_t)sock, level, opt, &cur, &len) == 0) ecn = cur & 3;
    int val = ((int)dscp << 2) | ecn;
    if (setsockopt((proven_native_socket_t)sock, level, opt, &val, (socklen_t)sizeof val) != 0) return net_fail();
    if (got) *got = dscp;
    return PROVEN_SYS_NET_OK;
#endif
}

#if defined(_WIN32) || defined(_WIN64)
/* D-113 / D-115: nearest traffic type (0, 8, 40, 56; tie -> lower). */
static int qwave_fallback_tt(proven_u8 dscp, proven_u8 *out_mark) {
    if (dscp <= 4)  { *out_mark = 0;  return PROVEN_QOS_TT_BEST_EFFORT; }
    if (dscp <= 24) { *out_mark = 8;  return PROVEN_QOS_TT_BACKGROUND; }
    if (dscp <= 48) { *out_mark = 40; return PROVEN_QOS_TT_AUDIO_VIDEO; }
    *out_mark = 56;
    return PROVEN_QOS_TT_VOICE;
}

static proven_u8 qwave_query_dscp(HANDLE qh, proven_qos_flowid_t fid, proven_u8 fallback) {
    proven_qos_packet_priority_t prio;
    memset(&prio, 0, sizeof prio);
    ULONG sz = (ULONG)sizeof prio;
    if (g_qwave_query(qh, fid, PROVEN_QOS_QUERY_PACKET_PRIORITY, &sz, &prio, 0, NULL)) {
        return (proven_u8)(prio.ConformantDSCPValue & 63u);
    }
    return fallback;
}

proven_sys_net_result_t proven_sys_net_udp_qwave_set(proven_sys_socket_t sock, proven_uintptr_t *qos_handle,
                                                     const proven_sys_net_addr_t *dest, proven_u8 dscp,
                                                     proven_u32 *flow_id, bool is_existing, proven_u8 *got) {
    if (got) *got = 0;
    if (!qwave_ready()) return PROVEN_SYS_NET_UNSUPPORTED;
    struct sockaddr_storage ss;
    if (to_native(dest, &ss) == 0) return PROVEN_SYS_NET_ADDR_INVALID;
    HANDLE qh = (HANDLE)*qos_handle;
    if (!qh) {
        proven_qos_version_t ver = { 1, 0 };
        if (!g_qwave_create(&ver, &qh) || !qh) {
            DWORD e = GetLastError();
            if (e == ERROR_ACCESS_DENIED || e == ERROR_SERVICE_DEPENDENCY_FAIL) return PROVEN_SYS_NET_DENIED;
            return PROVEN_SYS_NET_ERROR;
        }
        *qos_handle = (proven_uintptr_t)qh;
    }

    proven_u8 fb_mark = 0;
    int tt = qwave_fallback_tt(dscp, &fb_mark);
    const bool force_fb = atomic_load_explicit(&g_dscp_force_fallback, memory_order_relaxed);
    DWORD dscp_val = (DWORD)dscp;

    if (!is_existing) {
        proven_qos_flowid_t fid = 0;
        if (!g_qwave_add(qh, (SOCKET)sock, (PSOCKADDR)&ss, tt, PROVEN_QOS_NON_ADAPTIVE_FLOW, &fid)) {
            DWORD e = GetLastError();
            if (e == ERROR_NOT_FOUND) return PROVEN_SYS_NET_UNSUPPORTED;
            if (e == ERROR_ACCESS_DENIED) return PROVEN_SYS_NET_DENIED;
            return PROVEN_SYS_NET_ERROR;
        }
        bool arbitrary_ok = false;
        if (!force_fb) {
            if (g_qwave_set(qh, fid, PROVEN_QOS_SET_OUTGOING_DSCP, (ULONG)sizeof dscp_val, &dscp_val, 0, NULL)) {
                arbitrary_ok = true;
            } else if (GetLastError() != ERROR_ACCESS_DENIED) {
                (void)g_qwave_remove(qh, (SOCKET)sock, fid, 0);
                return PROVEN_SYS_NET_ERROR;
            }
        }
        *flow_id = (proven_u32)fid;
        if (got) *got = qwave_query_dscp(qh, fid, arbitrary_ok ? dscp : fb_mark);
        return PROVEN_SYS_NET_OK;
    }

    proven_qos_flowid_t fid = (proven_qos_flowid_t)*flow_id;
    if (force_fb) {
        /* Recreate flow so a previously set arbitrary DSCP (elevated process) is cleared. */
        (void)g_qwave_remove(qh, (SOCKET)sock, fid, 0);
        *flow_id = 0;
        proven_qos_flowid_t fid2 = 0;
        if (!g_qwave_add(qh, (SOCKET)sock, (PSOCKADDR)&ss, tt, PROVEN_QOS_NON_ADAPTIVE_FLOW, &fid2)) {
            DWORD e = GetLastError();
            if (e == ERROR_NOT_FOUND) return PROVEN_SYS_NET_UNSUPPORTED;
            if (e == ERROR_ACCESS_DENIED) return PROVEN_SYS_NET_DENIED;
            return PROVEN_SYS_NET_ERROR;
        }
        *flow_id = (proven_u32)fid2;
        if (got) *got = qwave_query_dscp(qh, fid2, fb_mark);
        return PROVEN_SYS_NET_OK;
    }
    if (g_qwave_set(qh, fid, PROVEN_QOS_SET_OUTGOING_DSCP, (ULONG)sizeof dscp_val, &dscp_val, 0, NULL)) {
        if (got) *got = qwave_query_dscp(qh, fid, dscp);
        return PROVEN_SYS_NET_OK;
    }
    if (GetLastError() == ERROR_ACCESS_DENIED) {
        if (!g_qwave_set(qh, fid, PROVEN_QOS_SET_TRAFFIC_TYPE, (ULONG)sizeof tt, &tt, 0, NULL)) {
            return PROVEN_SYS_NET_ERROR;
        }
        if (got) *got = qwave_query_dscp(qh, fid, fb_mark);
        return PROVEN_SYS_NET_OK;
    }
    return PROVEN_SYS_NET_ERROR;
}

void proven_sys_net_udp_qwave_remove(proven_sys_socket_t sock, proven_uintptr_t qos_handle, proven_u32 flow_id) {
    if (qos_handle && flow_id && qwave_ready()) {
        (void)g_qwave_remove((HANDLE)qos_handle, (SOCKET)sock, (proven_qos_flowid_t)flow_id, 0);
    }
}

void proven_sys_net_udp_qwave_close_handle(proven_uintptr_t qos_handle) {
    if (qos_handle && qwave_ready()) {
        (void)g_qwave_close((HANDLE)qos_handle);
    }
}
#endif

#if defined(__linux__) || defined(_WIN32) || defined(_WIN64)
/* ECN on sends (RFC-0035): a control message per send. A system that refuses it - before it has
 * ever taken one - is not asked again in this process, and what was to go marked goes unmarked:
 * the connection's ECN validation then fails on its own. */
static atomic_bool g_ecn_refused;
static atomic_bool g_ecn_worked;

static bool ecn_refusal(bool refused) {
    if (!refused || atomic_load_explicit(&g_ecn_worked, memory_order_relaxed)) return false;
    atomic_store_explicit(&g_ecn_refused, true, memory_order_relaxed);
    return true;
}

#if defined(__linux__)
/* One sendmsg of `n` bytes: datagrams of `gso` bytes when not 0 (UDP_SEGMENT), with the ECN field
 * `ecn` when not 0 (with the DSCP above it: the control message is the whole byte). 0 when sent (`*sent` bytes), else the error. */
static int msg_send(proven_sys_socket_t sock, const unsigned char *p, proven_size_t n, proven_size_t gso, const struct sockaddr_storage *ss,
                    proven_native_len_t sl, proven_sys_net_family_t family, proven_u8 ecn, proven_size_t *sent) {
    struct iovec iov = { .iov_base = (void *)(proven_uintptr_t)p, .iov_len = (size_t)n };
    union { char b[CMSG_SPACE(sizeof(proven_u16)) + CMSG_SPACE(sizeof(int))]; struct cmsghdr align; } ctl;
    memset(&ctl, 0, sizeof ctl);
    struct msghdr msg;
    memset(&msg, 0, sizeof msg);
    msg.msg_name = (void *)(proven_uintptr_t)ss;
    msg.msg_namelen = sl;
    msg.msg_iov = &iov;
    msg.msg_iovlen = 1;
    msg.msg_control = ctl.b;
    msg.msg_controllen = sizeof ctl.b;
    size_t used = 0;
    struct cmsghdr *c = CMSG_FIRSTHDR(&msg);
#if defined(UDP_SEGMENT)
    if (gso) {
        c->cmsg_level = IPPROTO_UDP;
        c->cmsg_type = UDP_SEGMENT;
        c->cmsg_len = CMSG_LEN(sizeof(proven_u16));
        const proven_u16 size = (proven_u16)gso;
        memcpy(CMSG_DATA(c), &size, sizeof size);
        used += CMSG_SPACE(sizeof(proven_u16));
        c = CMSG_NXTHDR(&msg, c);
    }
#else
    (void)gso;
#endif
    if (ecn) {
        const int tos = ecn;
        c->cmsg_level = family == PROVEN_SYS_NET_FAMILY_IPV6 ? IPPROTO_IPV6 : IPPROTO_IP;
        c->cmsg_type = family == PROVEN_SYS_NET_FAMILY_IPV6 ? IPV6_TCLASS : IP_TOS;
        c->cmsg_len = CMSG_LEN(sizeof(int));
        memcpy(CMSG_DATA(c), &tos, sizeof tos);
        used += CMSG_SPACE(sizeof(int));
    }
    msg.msg_controllen = used;
    if (used == 0) msg.msg_control = NULL;
    for (;;) {
        const ssize_t k = sendmsg((proven_native_socket_t)sock, &msg, NATIVE_SEND_FLAGS);
        if (k >= 0) { *sent = (proven_size_t)k; return 0; }
        const int e = net_last_error();
        if (!net_interrupted(e)) return e;
    }
}

static bool msg_would_block(int e) {
    return e == EAGAIN
#if defined(EWOULDBLOCK) && EWOULDBLOCK != EAGAIN
        || e == EWOULDBLOCK
#endif
        ;
}
#define MSG_REFUSED(e) ((e) == EINVAL || (e) == ENOPROTOOPT || (e) == EOPNOTSUPP)
#elif defined(_WIN32) || defined(_WIN64)
static int msg_send(proven_sys_socket_t sock, const unsigned char *p, proven_size_t n, proven_size_t gso, const struct sockaddr_storage *ss,
                    proven_native_len_t sl, proven_sys_net_family_t family, proven_u8 ecn, proven_size_t *sent) {
    WSABUF b = { .len = (ULONG)n, .buf = (CHAR *)(proven_uintptr_t)p };
    union { char b[WSA_CMSG_SPACE(sizeof(DWORD)) + WSA_CMSG_SPACE(sizeof(INT))]; WSACMSGHDR align; } ctl;
    memset(&ctl, 0, sizeof ctl);
    WSAMSG msg;
    memset(&msg, 0, sizeof msg);
    msg.name = (LPSOCKADDR)(proven_uintptr_t)ss;
    msg.namelen = sl;
    msg.lpBuffers = &b;
    msg.dwBufferCount = 1;
    msg.Control.buf = ctl.b;
    msg.Control.len = (ULONG)sizeof ctl.b;
    ULONG used = 0;
    WSACMSGHDR *c = WSA_CMSG_FIRSTHDR(&msg);
    if (gso) {
        c->cmsg_level = IPPROTO_UDP;
        c->cmsg_type = UDP_SEND_MSG_SIZE;
        c->cmsg_len = WSA_CMSG_LEN(sizeof(DWORD));
        const DWORD size = (DWORD)gso;
        memcpy(WSA_CMSG_DATA(c), &size, sizeof size);
        used += (ULONG)WSA_CMSG_SPACE(sizeof(DWORD));
        c = WSA_CMSG_NXTHDR(&msg, c);
    }
    if (ecn) {
        const INT mark = ecn & 3;
        c->cmsg_level = family == PROVEN_SYS_NET_FAMILY_IPV6 ? IPPROTO_IPV6 : IPPROTO_IP;
        c->cmsg_type = family == PROVEN_SYS_NET_FAMILY_IPV6 ? IPV6_ECN : IP_ECN;
        c->cmsg_len = WSA_CMSG_LEN(sizeof(INT));
        memcpy(WSA_CMSG_DATA(c), &mark, sizeof mark);
        used += (ULONG)WSA_CMSG_SPACE(sizeof(INT));
    }
    msg.Control.len = used;
    if (used == 0) msg.Control.buf = NULL;
    DWORD k = 0;
    if (WSASendMsg((proven_native_socket_t)sock, &msg, 0, &k, NULL, NULL) == 0) { *sent = (proven_size_t)k; return 0; }
    return net_last_error();
}

static bool msg_would_block(int e) { return e == WSAEWOULDBLOCK; }
#define MSG_REFUSED(e) ((e) == WSAEINVAL || (e) == WSAENOPROTOOPT || (e) == WSAEOPNOTSUPP)
#endif
#endif

proven_sys_net_result_t proven_sys_net_send_segments(proven_sys_socket_t sock, const void *buf, proven_size_t total,
                                                     proven_size_t seg, const proven_sys_net_addr_t *to, proven_u8 ecn, proven_size_t *sent) {
    const unsigned char *p = (const unsigned char *)buf;
    *sent = 0;
    if (total == 0) return PROVEN_SYS_NET_OK;
    if (seg == 0 || total > PROVEN_SYS_NET_SEGMENTS_MAX_BYTES || (total + seg - 1) / seg > PROVEN_SYS_NET_SEGMENTS_MAX_COUNT) return PROVEN_SYS_NET_TOO_BIG;
#if defined(__linux__) || defined(_WIN32) || defined(_WIN64)
    proven_u8 mark = atomic_load_explicit(&g_ecn_refused, memory_order_relaxed) || (ecn & 3) == 0 ? 0 : ecn;
    bool gso = false;
#if (defined(__linux__) && defined(UDP_SEGMENT)) || defined(_WIN32) || defined(_WIN64)
    if (total > seg && !net_segments_off()) {
        gso_probe(sock);
        gso = !atomic_load_explicit(&g_gso_refused, memory_order_relaxed);
    }
#endif
    if (gso || mark) {
        struct sockaddr_storage ss;
        const proven_native_len_t sl = to_native(to, &ss);
        if (sl == 0) return PROVEN_SYS_NET_ADDR_INVALID;
        /* GSO (Linux) or USO (Windows): one call. */
        while (gso) {
            proven_size_t n = 0;
            const int e = msg_send(sock, p, total, seg, &ss, sl, to->family, mark, &n);
            if (e == 0) {
                atomic_store_explicit(&g_gso_worked, true, memory_order_relaxed);
                if (mark) atomic_store_explicit(&g_ecn_worked, true, memory_order_relaxed);
                *sent = n;
                return n == total ? PROVEN_SYS_NET_OK : PROVEN_SYS_NET_ERROR;
            }
            if (msg_would_block(e)) return PROVEN_SYS_NET_WOULD_BLOCK;
            if (mark && ecn_refusal(MSG_REFUSED(e))) { mark = 0; continue; }   /* the mark, not the batch: again without it */
            /* Any other failure: this batch goes one datagram at a time - not dropped, which would
             * read as a path that lost them all. Remembered for the process only while GSO has
             * never worked here: afterwards the same errors (EINVAL when a route's MTU has
             * shrunk below the segment size, EMSGSIZE) belong to this batch, not to the kernel. */
            if (MSG_REFUSED(e) && !atomic_load_explicit(&g_gso_worked, memory_order_relaxed))
                atomic_store_explicit(&g_gso_refused, true, memory_order_relaxed);
            break;
        }
        /* One datagram at a time, marked. */
        while (mark && *sent < total) {
            const proven_size_t n = total - *sent < seg ? total - *sent : seg;
            proven_size_t k = 0;
            const int e = msg_send(sock, p + *sent, n, 0, &ss, sl, to->family, mark, &k);
            if (e == 0) {
                atomic_store_explicit(&g_ecn_worked, true, memory_order_relaxed);
                if (k != n) return PROVEN_SYS_NET_ERROR;
                *sent += n;
                continue;
            }
            if (msg_would_block(e)) return PROVEN_SYS_NET_WOULD_BLOCK;
            if (ecn_refusal(MSG_REFUSED(e))) { mark = 0; break; }
            return net_reason(e);
        }
    }
#else
    (void)ecn;
#endif
    while (*sent < total) {
        const proven_size_t n = total - *sent < seg ? total - *sent : seg;
        const proven_sys_net_result_t r = proven_sys_net_send_to(sock, p + *sent, n, to);
        if (r != PROVEN_SYS_NET_OK) return r;
        *sent += n;
    }
    return PROVEN_SYS_NET_OK;
}

proven_sys_net_result_t proven_sys_net_udp_ecn(proven_sys_socket_t sock, proven_sys_net_family_t family) {
    const bool v6 = family == PROVEN_SYS_NET_FAMILY_IPV6;
#if defined(__linux__) && defined(IP_RECVTOS) && defined(IPV6_RECVTCLASS)
    const int on = 1;
    return setsockopt((proven_native_socket_t)sock, v6 ? IPPROTO_IPV6 : IPPROTO_IP, v6 ? IPV6_RECVTCLASS : IP_RECVTOS, &on, (socklen_t)sizeof on) == 0
        ? PROVEN_SYS_NET_OK : PROVEN_SYS_NET_UNSUPPORTED;
#elif defined(_WIN32) || defined(_WIN64)
    /* Read through WSARecvMsg's control data only. */
    proven_native_socket_t ns = (proven_native_socket_t)sock;
    if (!net_recvmsg(ns)) return PROVEN_SYS_NET_UNSUPPORTED;
    const DWORD on = 1;
    return setsockopt(ns, v6 ? IPPROTO_IPV6 : IPPROTO_IP, v6 ? IPV6_ECN : IP_ECN, (const char *)&on, (int)sizeof on) == 0
        ? PROVEN_SYS_NET_OK : PROVEN_SYS_NET_UNSUPPORTED;
#else
    (void)sock; (void)v6;
    return PROVEN_SYS_NET_UNSUPPORTED;
#endif
}

proven_sys_net_result_t proven_sys_net_udp_gro(proven_sys_socket_t sock) {
#if defined(__linux__) && defined(UDP_GRO)
    if (net_segments_off()) return PROVEN_SYS_NET_UNSUPPORTED;
    const int on = 1;
    return setsockopt((proven_native_socket_t)sock, IPPROTO_UDP, UDP_GRO, &on, (socklen_t)sizeof on) == 0 ? PROVEN_SYS_NET_OK : PROVEN_SYS_NET_UNSUPPORTED;
#elif defined(_WIN32) || defined(_WIN64)
    /* URO, coalescing no more than a batch, so that a receive always fits the drivers' buffer. */
    if (net_segments_off()) return PROVEN_SYS_NET_UNSUPPORTED;
    /* Only with WSARecvMsg at hand: without it the size of a coalesced receive could not be read. */
    proven_native_socket_t ns = (proven_native_socket_t)sock;
    if (!net_recvmsg(ns)) return PROVEN_SYS_NET_UNSUPPORTED;
    const DWORD most = (DWORD)PROVEN_SYS_NET_SEGMENTS_MAX_BYTES;
    return setsockopt((proven_native_socket_t)sock, IPPROTO_UDP, UDP_RECV_MAX_COALESCED_SIZE, (const char *)&most, (int)sizeof most) == 0 ? PROVEN_SYS_NET_OK : PROVEN_SYS_NET_UNSUPPORTED;
#else
    (void)sock;
    return PROVEN_SYS_NET_UNSUPPORTED;
#endif
}

proven_sys_net_result_t proven_sys_net_udp_dontfrag(proven_sys_socket_t sock, proven_sys_net_family_t family) {
    int level = -1, name = -1, value = 1;
    if (family == PROVEN_SYS_NET_FAMILY_IPV4) {
#if defined(IP_MTU_DISCOVER) && defined(IP_PMTUDISC_PROBE)
        level = IPPROTO_IP; name = IP_MTU_DISCOVER; value = IP_PMTUDISC_PROBE;
#elif defined(IP_MTU_DISCOVER) && defined(IP_PMTUDISC_DO)
        level = IPPROTO_IP; name = IP_MTU_DISCOVER; value = IP_PMTUDISC_DO;
#elif defined(IP_DONTFRAGMENT)
        level = IPPROTO_IP; name = IP_DONTFRAGMENT;
#elif defined(IP_DONTFRAG)
        level = IPPROTO_IP; name = IP_DONTFRAG;
#endif
    } else if (family == PROVEN_SYS_NET_FAMILY_IPV6) {
#if defined(IPV6_MTU_DISCOVER) && defined(IPV6_PMTUDISC_PROBE)
        level = IPPROTO_IPV6; name = IPV6_MTU_DISCOVER; value = IPV6_PMTUDISC_PROBE;
#elif defined(IPV6_MTU_DISCOVER) && defined(IPV6_PMTUDISC_DO)
        level = IPPROTO_IPV6; name = IPV6_MTU_DISCOVER; value = IPV6_PMTUDISC_DO;
#elif defined(IPV6_DONTFRAG)
        level = IPPROTO_IPV6; name = IPV6_DONTFRAG;
#endif
    }
    if (level < 0) return PROVEN_SYS_NET_UNSUPPORTED;
    return setsockopt((proven_native_socket_t)sock, level, name, (const char *)&value, (proven_native_len_t)sizeof value) == 0 ? PROVEN_SYS_NET_OK : net_fail();
}

proven_sys_net_result_t proven_sys_net_recv_segments(proven_sys_socket_t sock, void *buf, proven_size_t cap,
                                                     proven_size_t *received, proven_size_t *seg, proven_u8 *ecn, proven_sys_net_addr_t *from) {
    *seg = 0;
    if (ecn) *ecn = 0;
#if defined(__linux__)
    *received = 0;
    for (;;) {
        struct sockaddr_storage ss;
        memset(&ss, 0, sizeof ss);
        struct iovec iov = { .iov_base = buf, .iov_len = (size_t)clamp_len(cap) };
        union { char b[CMSG_SPACE(sizeof(int)) * 4]; struct cmsghdr align; } ctl;
        struct msghdr msg;
        memset(&msg, 0, sizeof msg);
        msg.msg_name = &ss;
        msg.msg_namelen = (socklen_t)sizeof ss;
        msg.msg_iov = &iov;
        msg.msg_iovlen = 1;
        msg.msg_control = ctl.b;
        msg.msg_controllen = sizeof ctl.b;
        const ssize_t n = recvmsg((proven_native_socket_t)sock, &msg, 0);
        if (n >= 0) {
            *received = (proven_size_t)n;
            if (from) from_native(&ss, msg.msg_namelen, from);
            for (struct cmsghdr *c = CMSG_FIRSTHDR(&msg); c; c = CMSG_NXTHDR(&msg, c)) {
                const int mark = ecn_of(c);
                if (mark >= 0) { if (ecn) *ecn = (proven_u8)mark; continue; }
#if defined(UDP_GRO)
                if (c->cmsg_level != IPPROTO_UDP || c->cmsg_type != UDP_GRO) continue;
                int size = 0;
                memcpy(&size, CMSG_DATA(c), sizeof size);
                if (size > 0 && (proven_size_t)size < *received) *seg = (proven_size_t)size;
#endif
            }
            return (msg.msg_flags & MSG_TRUNC) ? PROVEN_SYS_NET_TRUNCATED : PROVEN_SYS_NET_OK;
        }
        const int e = net_last_error();
        if (net_interrupted(e)) continue;
        return net_reason(e);
    }
#elif defined(_WIN32) || defined(_WIN64)
    /* URO: WSARecvMsg, for the segment size in UDP_COALESCED_INFO. */
    proven_native_socket_t ns = (proven_native_socket_t)sock;
    const LPFN_WSARECVMSG recvmsg_fn = net_recvmsg(ns);
    if (!recvmsg_fn || net_segments_off()) return proven_sys_net_recv_from(sock, buf, cap, received, from);
    *received = 0;
    struct sockaddr_storage ss;
    memset(&ss, 0, sizeof ss);
    WSABUF b = { .len = (ULONG)clamp_len(cap), .buf = (CHAR *)buf };
    union { char b[WSA_CMSG_SPACE(sizeof(DWORD)) * 4]; WSACMSGHDR align; } ctl;
    WSAMSG msg;
    memset(&msg, 0, sizeof msg);
    msg.name = (LPSOCKADDR)&ss;
    msg.namelen = (INT)sizeof ss;
    msg.lpBuffers = &b;
    msg.dwBufferCount = 1;
    msg.Control.buf = ctl.b;
    msg.Control.len = (ULONG)sizeof ctl.b;
    DWORD n = 0;
    if (recvmsg_fn(ns, &msg, &n, NULL, NULL) != 0) {
        const int e = net_last_error();
        if (e != WSAEMSGSIZE) return net_reason(e);
        /* The buffer was filled and the rest of the datagram discarded. */
        *received = (proven_size_t)clamp_len(cap);
        if (from) from_native(&ss, msg.namelen, from);
        return PROVEN_SYS_NET_TRUNCATED;
    }
    *received = (proven_size_t)n;
    if (from) from_native(&ss, msg.namelen, from);
    for (WSACMSGHDR *c = WSA_CMSG_FIRSTHDR(&msg); c; c = WSA_CMSG_NXTHDR(&msg, c)) {
        const int mark = ecn_of(c);
        if (mark >= 0) { if (ecn) *ecn = (proven_u8)mark; continue; }
        if (c->cmsg_level != IPPROTO_UDP || c->cmsg_type != UDP_COALESCED_INFO) continue;
        DWORD size = 0;
        memcpy(&size, WSA_CMSG_DATA(c), sizeof size);
        if (size > 0 && (proven_size_t)size < *received) *seg = (proven_size_t)size;
    }
    return (msg.dwFlags & MSG_TRUNC) ? PROVEN_SYS_NET_TRUNCATED : PROVEN_SYS_NET_OK;
#else
    return proven_sys_net_recv_from(sock, buf, cap, received, from);
#endif
}

proven_sys_net_result_t proven_sys_net_shutdown_write(proven_sys_socket_t sock) {
    if (shutdown((proven_native_socket_t)sock, NATIVE_SHUT_WR) != 0) return net_fail();
    return PROVEN_SYS_NET_OK;
}

proven_sys_net_result_t proven_sys_net_close(proven_sys_socket_t sock) {
    /* Not retried on EINTR: on Linux the descriptor is already gone, and closing it again could
     * close one that another thread has just been given. */
    if (native_close((proven_native_socket_t)sock) != 0) {
        int e = net_last_error();
        return net_interrupted(e) ? PROVEN_SYS_NET_OK : net_reason(e);
    }
    return PROVEN_SYS_NET_OK;
}

proven_sys_net_result_t proven_sys_net_local_addr(proven_sys_socket_t sock, proven_sys_net_addr_t *out) {
    struct sockaddr_storage ss;
    memset(&ss, 0, sizeof ss);
    proven_native_len_t len = (proven_native_len_t)sizeof ss;
    if (getsockname((proven_native_socket_t)sock, (struct sockaddr *)&ss, &len) != 0) return net_fail();
    from_native(&ss, len, out);
    return PROVEN_SYS_NET_OK;
}

proven_sys_net_result_t proven_sys_net_peer_addr(proven_sys_socket_t sock, proven_sys_net_addr_t *out) {
    struct sockaddr_storage ss;
    memset(&ss, 0, sizeof ss);
    proven_native_len_t len = (proven_native_len_t)sizeof ss;
    if (getpeername((proven_native_socket_t)sock, (struct sockaddr *)&ss, &len) != 0) return net_fail();
    from_native(&ss, len, out);
    return PROVEN_SYS_NET_OK;
}

proven_sys_net_result_t proven_sys_net_set_nodelay(proven_sys_socket_t sock, bool on) {
    int v = on ? 1 : 0;
    if (setsockopt((proven_native_socket_t)sock, IPPROTO_TCP, TCP_NODELAY, (const char *)&v, sizeof v) != 0) return net_fail();
    return PROVEN_SYS_NET_OK;
}

proven_sys_net_result_t proven_sys_net_set_unsent_max(proven_sys_socket_t sock, unsigned bytes) {
#ifdef TCP_NOTSENT_LOWAT
    int v = bytes > INT_MAX ? INT_MAX : (int)bytes;
    if (setsockopt((proven_native_socket_t)sock, IPPROTO_TCP, TCP_NOTSENT_LOWAT, (const char *)&v, sizeof v) != 0) return net_fail();
    return PROVEN_SYS_NET_OK;
#else
    (void)sock; (void)bytes;
    return PROVEN_SYS_NET_UNSUPPORTED;
#endif
}

proven_size_t proven_sys_net_wait_scratch_size(proven_size_t count) {
    if (count > PROVEN_SIZE_MAX / sizeof(proven_native_pollfd_t)) return PROVEN_SIZE_MAX;
    return count * sizeof(proven_native_pollfd_t);
}

proven_sys_net_result_t proven_sys_net_wait(proven_sys_net_wait_t *items, proven_size_t count,
                                            void *scratch, int timeout_ms, proven_size_t *ready) {
    *ready = 0;
    if (!net_ready()) return PROVEN_SYS_NET_ERROR;
    proven_native_pollfd_t *fds = scratch;
    proven_size_t active = 0;
    for (proven_size_t i = 0; i < count; ++i) {
        fds[i].fd = (proven_native_socket_t)items[i].sock;
        fds[i].events = 0;
        fds[i].revents = 0;
        if (items[i].want & PROVEN_SYS_NET_READABLE) fds[i].events |= NATIVE_POLL_IN;
        if (items[i].want & PROVEN_SYS_NET_WRITABLE) fds[i].events |= NATIVE_POLL_OUT;
        /* A descriptor that is negative is passed over, by poll and by WSAPoll alike: the
         * way to keep an item in the list and out of the wait. */
        if (items[i].want & PROVEN_SYS_NET_IGNORE) { fds[i].fd = (proven_native_socket_t)-1; fds[i].events = 0; }
        else active++;
        items[i].got = 0;
    }
#if defined(_WIN32) || defined(_WIN64)
    if (active == 0) {
        /* WSAPoll refuses a set with nothing to wait on; such a wait is a sleep. */
        if (timeout_ms != 0) Sleep(timeout_ms < 0 ? INFINITE : (DWORD)timeout_ms);
        return PROVEN_SYS_NET_OK;
    }
    int n = WSAPoll(fds, (ULONG)count, timeout_ms);
#else
    (void)active;
    int n = poll(fds, (nfds_t)count, timeout_ms);
#endif
    if (n < 0) {
        int e = net_last_error();
        return net_interrupted(e) ? PROVEN_SYS_NET_OK : net_reason(e);
    }
    for (proven_size_t i = 0; i < count; ++i) {
        /* (Of an item that was left out nothing is taken: poll leaves 0 there, WSAPoll may not.) */
        short r = (items[i].want & PROVEN_SYS_NET_IGNORE) ? 0 : fds[i].revents;
        proven_u8 got = 0;
        if (r & NATIVE_POLL_IN) got |= PROVEN_SYS_NET_READABLE;
        if (r & NATIVE_POLL_OUT) got |= PROVEN_SYS_NET_WRITABLE;
        /* A hang-up means the call that was asked about will not wait: a read returns the end
         * of input, a write its error. Windows reports a peer's orderly close as a hang-up
         * alone, where Linux reports it as readable; both must read the same to the caller. */
        if (r & POLLHUP) got |= (proven_u8)(items[i].want & (PROVEN_SYS_NET_READABLE | PROVEN_SYS_NET_WRITABLE));
        if (r & (POLLERR | POLLNVAL)) got |= PROVEN_SYS_NET_FAILED;
        /* Whatever else the OS reported, something happened: an item that woke the wait must
         * not look idle, or the caller would wait again and spin. */
        if (r != 0 && got == 0) got = PROVEN_SYS_NET_FAILED;
        items[i].got = got;
        if (got) (*ready)++;
    }
    return PROVEN_SYS_NET_OK;
}

static _Atomic int g_resolve_mode_for_test;

void proven_sys_net_resolve_mode_for_test_(proven_sys_net_resolve_mode_t mode) {
    atomic_store_explicit(&g_resolve_mode_for_test, (int)mode, memory_order_release);
}

proven_sys_net_result_t proven_sys_net_resolve(const char *host, proven_u16 port,
                                               proven_sys_net_addr_t *out, proven_size_t cap,
                                               proven_size_t *count) {
    *count = 0;
    if (!net_ready()) return PROVEN_SYS_NET_ERROR;
    struct addrinfo hints;
    memset(&hints, 0, sizeof hints);
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    struct addrinfo *list = NULL;
    int mode = atomic_load_explicit(&g_resolve_mode_for_test, memory_order_acquire);
    int rc = 0;
    if (mode == PROVEN_SYS_NET_RESOLVE_FORCE_NONAME) {
        rc = EAI_NONAME;
    } else if (mode == PROVEN_SYS_NET_RESOLVE_FORCE_AGAIN) {
        rc = EAI_AGAIN;
    } else {
        rc = getaddrinfo(host, NULL, &hints, &list);
    }
    if (rc != 0) {
        if (list) freeaddrinfo(list);
        switch (rc) {
            case EAI_NONAME:
#if defined(EAI_NODATA) && EAI_NODATA != EAI_NONAME
            case EAI_NODATA:
#endif
                return PROVEN_SYS_NET_NOT_FOUND;
            case EAI_AGAIN:  return PROVEN_SYS_NET_TIMEOUT;   /* the name server did not answer */
            case EAI_MEMORY: return PROVEN_SYS_NET_LIMIT;
            default:         return PROVEN_SYS_NET_ERROR;
        }
    }
    for (struct addrinfo *ai = list; ai && *count < cap; ai = ai->ai_next) {
        if (ai->ai_family != AF_INET && ai->ai_family != AF_INET6) continue;
        struct sockaddr_storage ss;
        memset(&ss, 0, sizeof ss);
        proven_size_t n = (proven_size_t)ai->ai_addrlen < sizeof ss ? (proven_size_t)ai->ai_addrlen : sizeof ss;
        memcpy(&ss, ai->ai_addr, n);
        from_native(&ss, (proven_native_len_t)n, &out[*count]);
        out[*count].port = port;
        (*count)++;
    }
    freeaddrinfo(list);
    return *count > 0 ? PROVEN_SYS_NET_OK : PROVEN_SYS_NET_NOT_FOUND;
}

static void copy_utf8_trunc(char dst[64], const char *src) {
    if (!src) { dst[0] = '\0'; return; }
    const unsigned char *s = (const unsigned char *)src;
    proven_size_t pos = 0;
    while (s[pos] != '\0') {
        unsigned char c = s[pos];
        proven_size_t step = 1;
        if (c >= 0xF0u) step = 4;
        else if (c >= 0xE0u) step = 3;
        else if (c >= 0xC0u) step = 2;
        if (step > 1) {
            bool valid = true;
            for (proven_size_t k = 1; k < step; ++k) {
                if ((s[pos + k] & 0xC0u) != 0x80u) { valid = false; break; }
            }
            if (!valid) step = 1;
        }
        if (pos + step > 63u) break;
        pos += step;
    }
    if (pos > 0) memcpy(dst, src, pos);
    dst[pos] = '\0';
}

static bool is_ipv6_link_local(const proven_u8 ip[16]) {
    return ip[0] == 0xFEu && (ip[1] & 0xC0u) == 0x80u;
}

#if defined(_WIN32) || defined(_WIN64)
static void prefix_to_netmask(proven_sys_net_family_t family, unsigned prefix, proven_sys_net_addr_t *out) {
    memset(out, 0, sizeof *out);
    unsigned total_bits = (family == PROVEN_SYS_NET_FAMILY_IPV4) ? 32u :
                          (family == PROVEN_SYS_NET_FAMILY_IPV6) ? 128u : 0u;
    if (total_bits == 0 || prefix > total_bits) return;
    out->family = family;
    unsigned bytes = total_bits / 8u;
    for (unsigned i = 0; i < bytes; ++i) {
        if (prefix >= 8u) {
            out->ip[i] = 0xFFu;
            prefix -= 8u;
        } else if (prefix > 0u) {
            out->ip[i] = (proven_u8)(0xFFu << (8u - prefix));
            prefix = 0u;
        } else {
            out->ip[i] = 0u;
        }
    }
}
#endif

static void compute_v4_broadcast(const proven_sys_net_addr_t *addr, const proven_sys_net_addr_t *mask,
                                 proven_sys_net_addr_t *out) {
    memset(out, 0, sizeof *out);
    if (addr->family != PROVEN_SYS_NET_FAMILY_IPV4 || mask->family != PROVEN_SYS_NET_FAMILY_IPV4) return;
    out->family = PROVEN_SYS_NET_FAMILY_IPV4;
    for (int i = 0; i < 4; ++i) {
        out->ip[i] = (proven_u8)(addr->ip[i] | (proven_u8)(~mask->ip[i]));
    }
}

proven_sys_net_result_t proven_sys_net_interfaces(proven_allocator_t alloc,
                                                  proven_sys_net_iface_cb cb, void *ctx) {
    if (!cb || !proven_alloc_is_valid(alloc)) return PROVEN_SYS_NET_ADDR_INVALID;
#if defined(_WIN32) || defined(_WIN64)
    if (!iphlp_ready()) return PROVEN_SYS_NET_UNSUPPORTED;
    const ULONG gaa_flags = GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST |
                            GAA_FLAG_SKIP_DNS_SERVER | GAA_FLAG_INCLUDE_PREFIX;
    const proven_size_t max_buf = (proven_size_t)64u * 1024u * 1024u;
    proven_size_t buf_size = 16384u;
    void *buf = NULL;
    ULONG rc = ERROR_BUFFER_OVERFLOW;

    for (int attempt = 0; attempt < 5; ++attempt) {
        if (buf_size > max_buf) {
            if (buf) alloc.free_fn(alloc.ctx, buf);
            return PROVEN_SYS_NET_NOMEM;
        }
        proven_result_mem_mut_t m = alloc.alloc_fn(alloc.ctx, buf_size, 16u);
        if (!proven_is_ok(m.err)) {
            if (buf) alloc.free_fn(alloc.ctx, buf);
            return PROVEN_SYS_NET_NOMEM;
        }
        if (buf) alloc.free_fn(alloc.ctx, buf);
        buf = m.value.ptr;

        ULONG len = (ULONG)buf_size;
        rc = g_gaa_fn(AF_UNSPEC, gaa_flags, NULL, (PIP_ADAPTER_ADDRESSES_LH)buf, &len);
        if (rc != ERROR_BUFFER_OVERFLOW) break;
        buf_size = ((proven_size_t)len > buf_size) ? (proven_size_t)len : (buf_size * 2u);
    }

    if (rc == ERROR_NO_DATA) {
        if (buf) alloc.free_fn(alloc.ctx, buf);
        return PROVEN_SYS_NET_OK;
    }
    if (rc != ERROR_SUCCESS) {
        if (buf) alloc.free_fn(alloc.ctx, buf);
        return PROVEN_SYS_NET_ERROR;
    }

    for (PIP_ADAPTER_ADDRESSES_LH a = (PIP_ADAPTER_ADDRESSES_LH)buf; a; a = a->Next) {
        char name_utf8[512];
        const char *name_src = a->AdapterName ? a->AdapterName : "";
        if (a->FriendlyName && a->FriendlyName[0] != L'\0') {
            int n = WideCharToMultiByte(CP_UTF8, 0, a->FriendlyName, -1,
                                        name_utf8, (int)sizeof name_utf8, NULL, NULL);
            if (n > 0) name_src = name_utf8;
        }

        proven_u32 base_flags = 0;
        if (a->OperStatus == IfOperStatusUp) base_flags |= PROVEN_SYS_NET_IF_UP;
        if (a->IfType == IF_TYPE_SOFTWARE_LOOPBACK) base_flags |= PROVEN_SYS_NET_IF_LOOPBACK;
        if (!(a->Flags & IP_ADAPTER_NO_MULTICAST)) base_flags |= PROVEN_SYS_NET_IF_MULTICAST;
        bool allow_bcast = (a->IfType != IF_TYPE_SOFTWARE_LOOPBACK &&
                            a->IfType != IF_TYPE_PPP &&
                            a->IfType != IF_TYPE_TUNNEL);

        for (PIP_ADAPTER_UNICAST_ADDRESS_LH u = a->FirstUnicastAddress; u; u = u->Next) {
            if (!u->Address.lpSockaddr) continue;
            int af = u->Address.lpSockaddr->sa_family;
            if (af != AF_INET && af != AF_INET6) continue;

            proven_sys_net_iface_t item;
            memset(&item, 0, sizeof item);
            copy_utf8_trunc(item.name, name_src);
            item.flags = base_flags;

            struct sockaddr_storage ss;
            memset(&ss, 0, sizeof ss);
            proven_size_t copy_len = (proven_size_t)u->Address.iSockaddrLength;
            if (copy_len > sizeof ss) copy_len = sizeof ss;
            memcpy(&ss, u->Address.lpSockaddr, copy_len);
            from_native(&ss, (proven_native_len_t)copy_len, &item.addr);
            item.addr.port = 0;

            if (af == AF_INET) {
                item.index = (proven_u32)a->IfIndex;
                if (allow_bcast) item.flags |= PROVEN_SYS_NET_IF_BROADCAST;
                prefix_to_netmask(PROVEN_SYS_NET_FAMILY_IPV4, (unsigned)u->OnLinkPrefixLength, &item.netmask);
                if (item.flags & PROVEN_SYS_NET_IF_BROADCAST) {
                    compute_v4_broadcast(&item.addr, &item.netmask, &item.broadcast);
                }
            } else {
                item.index = a->Ipv6IfIndex ? (proven_u32)a->Ipv6IfIndex : (proven_u32)a->IfIndex;
                if (is_ipv6_link_local(item.addr.ip) && item.addr.scope_id == 0) {
                    item.addr.scope_id = item.index;
                }
                prefix_to_netmask(PROVEN_SYS_NET_FAMILY_IPV6, (unsigned)u->OnLinkPrefixLength, &item.netmask);
            }

            if (!cb(ctx, &item)) {
                alloc.free_fn(alloc.ctx, buf);
                return PROVEN_SYS_NET_OK;
            }
        }
    }

    if (buf) alloc.free_fn(alloc.ctx, buf);
    return PROVEN_SYS_NET_OK;
#else
    (void)alloc;
    struct ifaddrs *list = NULL;
    if (getifaddrs(&list) != 0) return net_fail();

    for (struct ifaddrs *ifa = list; ifa; ifa = ifa->ifa_next) {
        if (!ifa->ifa_addr) continue;
        int af = ifa->ifa_addr->sa_family;
        if (af != AF_INET && af != AF_INET6) continue;

        proven_sys_net_iface_t item;
        memset(&item, 0, sizeof item);
        copy_utf8_trunc(item.name, ifa->ifa_name);
        item.index = (proven_u32)if_nametoindex(ifa->ifa_name);

        struct sockaddr_storage ss;
        memset(&ss, 0, sizeof ss);
        proven_size_t addr_len = (af == AF_INET) ? sizeof(struct sockaddr_in) : sizeof(struct sockaddr_in6);
        memcpy(&ss, ifa->ifa_addr, addr_len);
        from_native(&ss, (proven_native_len_t)addr_len, &item.addr);
        item.addr.port = 0;

        if (af == AF_INET6 && is_ipv6_link_local(item.addr.ip) && item.addr.scope_id == 0) {
            item.addr.scope_id = item.index;
        }

        if (ifa->ifa_netmask &&
            (ifa->ifa_netmask->sa_family == af || ifa->ifa_netmask->sa_family == AF_UNSPEC)) {
            struct sockaddr_storage nm;
            memset(&nm, 0, sizeof nm);
            memcpy(&nm, ifa->ifa_netmask, addr_len);
            nm.ss_family = (sa_family_t)af;
            from_native(&nm, (proven_native_len_t)addr_len, &item.netmask);
            item.netmask.port = 0;
            item.netmask.scope_id = 0;
        }

        if (ifa->ifa_flags & IFF_UP) item.flags |= PROVEN_SYS_NET_IF_UP;
        if (ifa->ifa_flags & IFF_LOOPBACK) item.flags |= PROVEN_SYS_NET_IF_LOOPBACK;
        if (ifa->ifa_flags & IFF_MULTICAST) item.flags |= PROVEN_SYS_NET_IF_MULTICAST;
        if (af == AF_INET && (ifa->ifa_flags & IFF_BROADCAST) && !(ifa->ifa_flags & IFF_LOOPBACK)) {
            item.flags |= PROVEN_SYS_NET_IF_BROADCAST;
            bool got_bcast = false;
            if (ifa->ifa_broadaddr && ifa->ifa_broadaddr->sa_family == AF_INET) {
                struct sockaddr_storage bc;
                memset(&bc, 0, sizeof bc);
                memcpy(&bc, ifa->ifa_broadaddr, sizeof(struct sockaddr_in));
                from_native(&bc, (proven_native_len_t)sizeof(struct sockaddr_in), &item.broadcast);
                item.broadcast.port = 0;
                if (item.broadcast.ip[0] || item.broadcast.ip[1] ||
                    item.broadcast.ip[2] || item.broadcast.ip[3]) {
                    got_bcast = true;
                } else {
                    memset(&item.broadcast, 0, sizeof item.broadcast);
                }
            }
            if (!got_bcast) {
                compute_v4_broadcast(&item.addr, &item.netmask, &item.broadcast);
            }
        }

        if (!cb(ctx, &item)) break;
    }

    freeifaddrs(list);
    return PROVEN_SYS_NET_OK;
#endif
}

// -----------------------------------------------------------------------------
// Selector: epoll, kqueue, or none
// -----------------------------------------------------------------------------

#if defined(__linux__)
#include <sys/epoll.h>

proven_sys_net_selector_kind_t proven_sys_net_selector_kind(void) { return PROVEN_SYS_NET_SELECTOR_EPOLL; }

proven_sys_net_result_t proven_sys_net_selector_open(proven_uintptr_t *out) {
    int fd = epoll_create1(EPOLL_CLOEXEC);
    if (fd < 0) return net_reason(errno);
    *out = (proven_uintptr_t)fd;
    return PROVEN_SYS_NET_OK;
}

void proven_sys_net_selector_close(proven_uintptr_t selector) {
    (void)close((int)selector);
}

proven_sys_net_result_t proven_sys_net_selector_set(proven_uintptr_t selector, proven_sys_socket_t sock,
                                                    proven_u8 want, void *tag, bool add) {
    struct epoll_event ev;
    memset(&ev, 0, sizeof ev);
    if (want & PROVEN_SYS_NET_READABLE) ev.events |= EPOLLIN;
    if (want & PROVEN_SYS_NET_WRITABLE) ev.events |= EPOLLOUT;
    /* An error and a hang-up are reported whether asked for or not, and for as long as they
     * last. Of a socket of which nothing is asked they are reported once: its owner is not
     * looking - a request that is paused - and a wait that returned at once every time would
     * spin. When something is asked again, they are reported again. */
    if (ev.events == 0) ev.events = EPOLLET;
    ev.data.ptr = tag;
    if (epoll_ctl((int)selector, add ? EPOLL_CTL_ADD : EPOLL_CTL_MOD, (int)sock, &ev) == 0) return PROVEN_SYS_NET_OK;
    if (errno == EEXIST) return PROVEN_SYS_NET_EXISTS;
    if (errno == ENOENT) return PROVEN_SYS_NET_NOT_FOUND;
    if (errno == ENOSPC || errno == ENOMEM) return PROVEN_SYS_NET_LIMIT;
    return net_reason(errno);
}

proven_sys_net_result_t proven_sys_net_selector_remove(proven_uintptr_t selector, proven_sys_socket_t sock) {
    struct epoll_event ev;
    memset(&ev, 0, sizeof ev);
    if (epoll_ctl((int)selector, EPOLL_CTL_DEL, (int)sock, &ev) == 0) return PROVEN_SYS_NET_OK;
    return errno == ENOENT ? PROVEN_SYS_NET_NOT_FOUND : net_reason(errno);
}

proven_sys_net_result_t proven_sys_net_selector_wait(proven_uintptr_t selector, proven_sys_net_event_t *events,
                                                     proven_size_t cap, int timeout_ms, proven_size_t *count) {
    struct epoll_event got[64];
    *count = 0;
    if (cap == 0) return PROVEN_SYS_NET_OK;
    int want = cap < 64 ? (int)cap : 64;
    int n = epoll_wait((int)selector, got, want, timeout_ms);
    if (n < 0) return errno == EINTR ? PROVEN_SYS_NET_OK : net_reason(errno);
    for (int i = 0; i < n; ++i) {
        proven_u8 g = 0;
        if (got[i].events & EPOLLIN) g |= PROVEN_SYS_NET_READABLE;
        if (got[i].events & EPOLLOUT) g |= PROVEN_SYS_NET_WRITABLE;
        /* A hang-up means neither a read nor a write will wait; which was asked is not known
         * here, so both are reported and the call that follows says what happened. */
        if (got[i].events & EPOLLHUP) g |= PROVEN_SYS_NET_READABLE | PROVEN_SYS_NET_WRITABLE;
        if (got[i].events & EPOLLERR) g |= PROVEN_SYS_NET_FAILED;
        if (g == 0) g = PROVEN_SYS_NET_FAILED;
        events[i].tag = got[i].data.ptr;
        events[i].got = g;
    }
    *count = (proven_size_t)n;
    return PROVEN_SYS_NET_OK;
}

#elif defined(__APPLE__) || defined(__FreeBSD__) || defined(__NetBSD__) || defined(__OpenBSD__) || defined(__DragonFly__)
#include <sys/event.h>
#include <sys/time.h>

/* Written from the manual pages. Like every BSD path in this unit it has not been compiled or
 * run by this project: no such host is available to it. */

proven_sys_net_selector_kind_t proven_sys_net_selector_kind(void) { return PROVEN_SYS_NET_SELECTOR_KQUEUE; }

proven_sys_net_result_t proven_sys_net_selector_open(proven_uintptr_t *out) {
    int fd = kqueue();
    if (fd < 0) return net_reason(errno);
    (void)fcntl(fd, F_SETFD, FD_CLOEXEC);
    *out = (proven_uintptr_t)fd;
    return PROVEN_SYS_NET_OK;
}

void proven_sys_net_selector_close(proven_uintptr_t selector) {
    (void)close((int)selector);
}

/* kqueue keeps one entry per (socket, filter). Each change is applied by itself so that
 * deleting a filter that was never added - which is not an error for this interface - can be
 * told from a real failure. */
static int kq_change(int kq, int sock, int filter, int flags, void *tag) {
    struct kevent ch;
    EV_SET(&ch, (uintptr_t)sock, filter, flags, 0, 0, tag);
    return kevent(kq, &ch, 1, NULL, 0, NULL) == 0 ? 0 : errno;
}

proven_sys_net_result_t proven_sys_net_selector_set(proven_uintptr_t selector, proven_sys_socket_t sock,
                                                    proven_u8 want, void *tag, bool add) {
    (void)add;      /* kqueue has no separate "modify": adding an existing filter replaces it */
    int kq = (int)selector;
    int e1 = kq_change(kq, (int)sock, EVFILT_READ, (want & PROVEN_SYS_NET_READABLE) ? EV_ADD : EV_DELETE, tag);
    int e2 = kq_change(kq, (int)sock, EVFILT_WRITE, (want & PROVEN_SYS_NET_WRITABLE) ? EV_ADD : EV_DELETE, tag);
    if (e1 != 0 && e1 != ENOENT) return net_reason(e1);
    if (e2 != 0 && e2 != ENOENT) return net_reason(e2);
    return PROVEN_SYS_NET_OK;
}

proven_sys_net_result_t proven_sys_net_selector_remove(proven_uintptr_t selector, proven_sys_socket_t sock) {
    int kq = (int)selector;
    int e1 = kq_change(kq, (int)sock, EVFILT_READ, EV_DELETE, NULL);
    int e2 = kq_change(kq, (int)sock, EVFILT_WRITE, EV_DELETE, NULL);
    if (e1 != 0 && e1 != ENOENT) return net_reason(e1);
    if (e2 != 0 && e2 != ENOENT) return net_reason(e2);
    return PROVEN_SYS_NET_OK;
}

proven_sys_net_result_t proven_sys_net_selector_wait(proven_uintptr_t selector, proven_sys_net_event_t *events,
                                                     proven_size_t cap, int timeout_ms, proven_size_t *count) {
    struct kevent got[64];
    struct timespec ts, *tp = NULL;
    *count = 0;
    if (cap == 0) return PROVEN_SYS_NET_OK;
    if (timeout_ms >= 0) {
        ts.tv_sec = timeout_ms / 1000;
        ts.tv_nsec = (long)(timeout_ms % 1000) * 1000000L;
        tp = &ts;
    }
    int n = kevent((int)selector, NULL, 0, got, cap < 64 ? (int)cap : 64, tp);
    if (n < 0) return errno == EINTR ? PROVEN_SYS_NET_OK : net_reason(errno);
    for (int i = 0; i < n; ++i) {
        proven_u8 g = 0;
        if (got[i].flags & EV_ERROR) g = PROVEN_SYS_NET_FAILED;
        else if (got[i].filter == EVFILT_READ) g = PROVEN_SYS_NET_READABLE;
        else if (got[i].filter == EVFILT_WRITE) g = PROVEN_SYS_NET_WRITABLE;
        else g = PROVEN_SYS_NET_FAILED;
        events[i].tag = got[i].udata;
        events[i].got = g;
    }
    *count = (proven_size_t)n;
    return PROVEN_SYS_NET_OK;
}

#else

proven_sys_net_selector_kind_t proven_sys_net_selector_kind(void) { return PROVEN_SYS_NET_SELECTOR_NONE; }

proven_sys_net_result_t proven_sys_net_selector_open(proven_uintptr_t *out) {
    (void)out;
    return PROVEN_SYS_NET_UNSUPPORTED;
}

void proven_sys_net_selector_close(proven_uintptr_t selector) { (void)selector; }

proven_sys_net_result_t proven_sys_net_selector_set(proven_uintptr_t selector, proven_sys_socket_t sock,
                                                    proven_u8 want, void *tag, bool add) {
    (void)selector; (void)sock; (void)want; (void)tag; (void)add;
    return PROVEN_SYS_NET_UNSUPPORTED;
}

proven_sys_net_result_t proven_sys_net_selector_remove(proven_uintptr_t selector, proven_sys_socket_t sock) {
    (void)selector; (void)sock;
    return PROVEN_SYS_NET_UNSUPPORTED;
}

proven_sys_net_result_t proven_sys_net_selector_wait(proven_uintptr_t selector, proven_sys_net_event_t *events,
                                                     proven_size_t cap, int timeout_ms, proven_size_t *count) {
    (void)selector; (void)events; (void)cap; (void)timeout_ms;
    *count = 0;
    return PROVEN_SYS_NET_UNSUPPORTED;
}

#endif

#else
/* A translation unit must not be empty. */
typedef int proven_sys_net_unused_t;
#endif
