/* SPDX-License-Identifier: MIT */
/* Port 0 with HTTP/3 where the system denies UDP a run of the numbers it hands to TCP in order (Windows does,
 * 200 at a time). Linux only: the test has a bind() of its own, which does that. */
#if defined(__linux__) && !defined(PROVEN_NO_HTTP3)
#ifndef _DEFAULT_SOURCE
#define _DEFAULT_SOURCE
#endif
#include <errno.h>
#include <unistd.h>
#include <arpa/inet.h>
#include <sys/socket.h>
#include <sys/syscall.h>
#include "proven.h"
#include "proven_test.h"
#include "test_unit_tls_pki.h"
#include "../net/src/proven_internal_http_event_client.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static proven_mem_view_t mv(const char *s) { return (proven_mem_view_t){ .ptr = (const proven_byte_t *)s, .size = strlen(s) }; }
static proven_allocator_t g_heap;
static proven_loop_t *g_loop;

/* UDP is denied 41000 to 41199 and TCP 41400 to 41599; numbers come in order, never one denied to the asker. */
static int g_tcp_next, g_udp_next, g_asked;
static bool denied(int port, bool dgram) { return dgram ? port >= 41000 && port < 41200 : port >= 41400 && port < 41600; }

int bind(int fd, const struct sockaddr *a, socklen_t n) {
    int type = 0;
    socklen_t tl = sizeof type;
    (void)getsockopt(fd, SOL_SOCKET, SO_TYPE, &type, &tl);
    if (a->sa_family != AF_INET) return (int)syscall(SYS_bind, fd, a, n);
    struct sockaddr_in in = *(const struct sockaddr_in *)(const void *)a;
    const bool dgram = type == SOCK_DGRAM;
    g_asked++;
    if (in.sin_port != 0) {
        if (denied(ntohs(in.sin_port), dgram)) { errno = EADDRINUSE; return -1; }
        return (int)syscall(SYS_bind, fd, a, n);
    }
    int *next = dgram ? &g_udp_next : &g_tcp_next;
    for (int k = 0; k < 1000; ++k) {
        const int p = *next;
        *next = p == 41999 ? 41000 : p + 1;
        if (denied(p, dgram)) continue;
        in.sin_port = htons((unsigned short)p);
        if (syscall(SYS_bind, fd, &in, n) == 0) return 0;
    }
    errno = EADDRINUSE;
    return -1;
}

static void srv_request(void *ctx, proven_http_stream_t *s, const proven_http_request_t *req) { (void)ctx; (void)req; (void)proven_http_stream_respond(s, 200, NULL, 0, mv("")); }

int main(void) {
    PROVEN_TEST_SUITE("port 0 is a port free for both TCP and UDP",
        "Where UDP is denied a long run of the numbers TCP is given in order, a server with HTTP/3 and a shared port still find one.",
        "Inspect ev_port_try and its two callers in net/src/http_event.c: every other try asks UDP for the number.");
    g_heap = proven_heap_allocator();
    PROVEN_TEST_ASSERT(proven_loop_create(g_heap, &g_loop) == PROVEN_OK, "a loop", "");
    PROVEN_TEST_ASSERT(tp_build(), "the test's certificates and keys are issued", "");
    static const proven_u8str_view_t h3[] = { { (const proven_byte_t *)"h3", 2 } };
    proven_tls_options_t so = { .alloc = g_heap, .certificate_pem = { (const proven_byte_t *)TP_SERVER_P256, strlen(TP_SERVER_P256) },
                                .private_key_pem = { (const proven_byte_t *)TP_SERVER_P256_KEY, strlen(TP_SERVER_P256_KEY) }, .alpn = h3, .alpn_count = 1 };
    proven_tls_config_t *tls = NULL;
    PROVEN_TEST_ASSERT(proven_tls_config_create(&so, &tls) == PROVEN_OK, "a TLS configuration", "");

    PROVEN_TEST_SECTION("both ways to listen", "TCP's numbers begin in UDP's run; UDP's begin outside TCP's, or in it.", "ev_port_try.");
    static const int from[] = { 41200, 41395, 41000, 41598 };
    for (int i = 0; i < 4; ++i) {
        proven_net_addr_t at = { 0 };
        g_tcp_next = 41000; g_udp_next = from[i]; g_asked = 0;
        proven_http_event_server_config_t cfg = { .on = { .on_request = srv_request }, .tls = tls, .http3 = true };
        proven_http_event_server_t *server = NULL;
        PROVEN_TEST_ASSERT(proven_http_event_server_create(g_loop, &cfg, &server) == PROVEN_OK, "a server", "");
        PROVEN_TEST_ASSERT(proven_http_event_server_listen(server, proven_net_addr_loopback(PROVEN_NET_FAMILY_IPV4, 0), &at) == PROVEN_OK &&
                           !denied(at.port, true) && !denied(at.port, false), "listens, on a port both may have", "");
        PROVEN_TEST_ASSERT(g_asked > 2, "which was not the first", "");
        proven_http_event_server_destroy(server);
        for (int r = 0; r < 3; ++r) PROVEN_TEST_ASSERT(proven_loop_poll(g_loop, PROVEN_NET_DONT_WAIT) == PROVEN_OK, "a round", "");

        g_tcp_next = 41000; g_udp_next = from[i];
        proven_http_event_port_t *p = NULL;
        PROVEN_TEST_ASSERT(proven_http_event_port_open(g_heap, proven_net_addr_loopback(PROVEN_NET_FAMILY_IPV4, 0), 2, true, &p, &at) == PROVEN_OK &&
                           !denied(at.port, true) && !denied(at.port, false), "a port for several loops, the same", "");
        proven_http_event_port_close(p);
        /* A port the caller names is not changed. */
        PROVEN_TEST_ASSERT(proven_http_event_port_open(g_heap, proven_net_addr_loopback(PROVEN_NET_FAMILY_IPV4, 41100), 2, true, &p, &at) == PROVEN_ERR_BUSY && p == NULL, "a named port UDP is denied: an error", "");
        /* Without HTTP/3 the first number will do. */
        g_tcp_next = 41000; g_asked = 0;
        PROVEN_TEST_ASSERT(proven_http_event_port_open(g_heap, proven_net_addr_loopback(PROVEN_NET_FAMILY_IPV4, 0), 1, false, &p, &at) == PROVEN_OK && denied(at.port, true) && g_asked == 1, "TCP alone takes what it is given", "");
        proven_http_event_port_close(p);
    }
    proven_tls_config_destroy(tls);
    proven_loop_destroy(g_loop);
    PROVEN_TEST_PASS("port 0 is a port free for both.");
    return 0;
}

#else
#include "proven.h"
#include "proven_test.h"
int main(void) {
    PROVEN_TEST_SUITE("port 0 is a port free for both TCP and UDP", "Linux, with HTTP/3: nothing to test here.", "");
    PROVEN_TEST_PASS("skipped");
    return 0;
}
#endif
