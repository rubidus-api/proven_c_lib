/* SPDX-License-Identifier: MIT */
#ifndef PROVEN_SYS_NET_INTERNAL_H
#define PROVEN_SYS_NET_INTERNAL_H

/* What proven_sys_net.c and proven_sys_net_port.c share: the systems' headers and the native side of a
 * socket. Included after proven_sys_net.h, once the unit has asked for its feature macros. */
#include "proven_sys_net.h"
#include <string.h>

#if defined(_WIN32) || defined(_WIN64)
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>
#include <mstcpip.h>
#include <mswsock.h>
#include <afunix.h>
#include <windows.h>
#include <iphlpapi.h>

typedef SOCKET proven_native_socket_t;
typedef int proven_native_len_t;
typedef WSAPOLLFD proven_native_pollfd_t;
#define NATIVE_INVALID INVALID_SOCKET
#define native_close closesocket

#ifndef SIO_UDP_CONNRESET
#define SIO_UDP_CONNRESET _WSAIOW(IOC_VENDOR, 12)
#endif
/* UDP send and receive offload (USO, URO), from the Windows SDK's ws2ipdef.h; mingw-w64's
 * headers have none of them. */
#ifndef IP_ECN
#define IP_ECN 50
#endif
#ifndef IPV6_ECN
#define IPV6_ECN 50
#endif
#ifndef UDP_SEND_MSG_SIZE
#define UDP_SEND_MSG_SIZE 2
#endif
#ifndef UDP_RECV_MAX_COALESCED_SIZE
#define UDP_RECV_MAX_COALESCED_SIZE 3
#endif
#ifndef UDP_COALESCED_INFO
#define UDP_COALESCED_INFO 3
#endif

#else
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <poll.h>
#include <unistd.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <sys/un.h>
#include <sys/uio.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <ifaddrs.h>
#include <net/if.h>
#if defined(__linux__)
#include <netinet/udp.h>
#include <linux/filter.h>
#endif

typedef int proven_native_socket_t;
typedef socklen_t proven_native_len_t;
typedef struct pollfd proven_native_pollfd_t;
#define NATIVE_INVALID (-1)
#define native_close close
#endif

/* Short names in the code, the library's prefix in the object file. */
#define net_ready proven_sys_net_ready_
#define net_reason proven_sys_net_reason_
#define net_fail proven_sys_net_fail_
#define net_segments_off proven_sys_net_segments_off_
#define net_recvmsg proven_sys_net_recvmsg_
#define native_open proven_sys_net_native_open_
#define native_family proven_sys_net_native_family_
#define native_prepare_accepted proven_sys_net_native_prepare_accepted_
#define native_connected proven_sys_net_native_connected_
#define to_native proven_sys_net_to_native_
#define from_native proven_sys_net_from_native_

bool net_ready(void);
proven_sys_net_result_t net_reason(int e);          /* of errno, or of a Winsock error */
proven_sys_net_result_t net_fail(void);             /* of the last one */
bool net_segments_off(void);                        /* the test switch: no segment offload */
proven_native_socket_t native_open(int af, int type);          /* non-blocking, not inherited */
int native_family(proven_sys_net_family_t family);             /* -1: none */
bool native_prepare_accepted(proven_native_socket_t s);
proven_native_len_t to_native(const proven_sys_net_addr_t *a, struct sockaddr_storage *out);
void from_native(const struct sockaddr_storage *in, proven_native_len_t len, proven_sys_net_addr_t *out);
#if defined(_WIN32) || defined(_WIN64)
bool native_connected(proven_sys_socket_t sock);
LPFN_WSARECVMSG net_recvmsg(proven_native_socket_t s);         /* the provider's WSARecvMsg, or NULL */
#endif

/* One call may not be asked for more than the platform's int-sized length. */
static inline int clamp_len(proven_size_t n) {
    return n > 0x40000000u ? 0x40000000 : (int)n;
}

#if defined(__linux__)
/* The ECN field in a received control message (IP_TOS: one byte; IPV6_TCLASS: an int), or -1
 * when the message is not one. */
static inline int ecn_of(const struct cmsghdr *c) {
    if (c->cmsg_level == IPPROTO_IP && c->cmsg_type == IP_TOS && c->cmsg_len >= CMSG_LEN(1)) return *(const unsigned char *)CMSG_DATA(c) & 3;
    if (c->cmsg_level == IPPROTO_IPV6 && c->cmsg_type == IPV6_TCLASS && c->cmsg_len >= CMSG_LEN(sizeof(int))) {
        int v = 0;
        memcpy(&v, CMSG_DATA(c), sizeof v);
        return v & 3;
    }
    return -1;
}
#elif defined(_WIN32) || defined(_WIN64)
static inline int ecn_of(const WSACMSGHDR *c) {
    const bool ip = c->cmsg_level == IPPROTO_IP && (c->cmsg_type == IP_ECN || c->cmsg_type == IP_TOS);
    const bool ip6 = c->cmsg_level == IPPROTO_IPV6 && (c->cmsg_type == IPV6_ECN || c->cmsg_type == IPV6_TCLASS);
    if ((!ip && !ip6) || c->cmsg_len < WSA_CMSG_LEN(sizeof(INT))) return -1;
    INT v = 0;
    memcpy(&v, WSA_CMSG_DATA(c), sizeof v);
    return v & 3;
}
#endif

#endif /* PROVEN_SYS_NET_INTERNAL_H */
