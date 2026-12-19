/* SPDX-License-Identifier: MIT */
#include "proven.h"
#include "proven_test.h"
#include "../net/src/proven_internal_net.h"
#include <limits.h>
#include <string.h>

/*
 * RFC-0079 phase 1 (D-112, D-113, D-114, D-115): UDP socket options -
 * open_ex with PROVEN_NET_UDP_REUSE_ADDR, broadcast, IPv4/IPv6 multicast
 * join/leave/TTL/loop/iface, buffer sizes, and DSCP marking (POSIX IP_TOS /
 * IPV6_TCLASS; Windows qWAVE per-destination flows with fallback and clear).
 */

static proven_mem_view_t mv(const char *s) {
    return (proven_mem_view_t){ .ptr = (const proven_byte_t *)s, .size = strlen(s) };
}

static bool is_mcast_skip_err(proven_err_t e) {
    return e == PROVEN_ERR_UNREACHABLE || e == PROVEN_ERR_NOT_FOUND ||
           e == PROVEN_ERR_UNSUPPORTED || e == PROVEN_ERR_IO ||
           e == PROVEN_ERR_PERMISSION;
}

int main(void) {
    PROVEN_TEST_SUITE("net: UDP socket options",
        "Verify RFC-0079 phase 1: open_ex reuse flag, broadcast, multicast options and shared delivery, buffers, DSCP, and clear_dscp.",
        "Inspect net/src/net.c and net/platform/proven_sys_net.c.");

    proven_net_udp_t u4;
    proven_net_addr_t u4_at;
    proven_err_t err = proven_net_udp_open(proven_net_addr_any(PROVEN_NET_FAMILY_IPV4, 0), &u4, &u4_at);
    if (err == PROVEN_ERR_PERMISSION || err == PROVEN_ERR_UNSUPPORTED) {
        PROVEN_TEST_INFO("SKIP: this environment refuses to open a UDP socket (error {}).", PROVEN_ARG((int)err));
        PROVEN_TEST_PASS("skipped: no sockets here.");
        return 0;
    }
    PROVEN_TEST_ASSERT(err == PROVEN_OK && u4_at.port != 0, "an IPv4 UDP socket opens", "");

    proven_net_addr_t mcast4 = proven_net_addr_ipv4(239, 255, 79, 1, 0);
    proven_net_addr_t unicast4 = proven_net_addr_ipv4(192, 0, 2, 1, 5004);
    proven_net_addr_t loop4 = proven_net_addr_loopback(PROVEN_NET_FAMILY_IPV4, 5004);
    proven_net_addr_t bcast4 = proven_net_addr_ipv4(255, 255, 255, 255, 5004);
    proven_byte_t v6_mcast_bytes[16] = { 0xff, 0x12, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x79, 0x01 };
    proven_net_addr_t mcast6 = proven_net_addr_ipv6(v6_mcast_bytes, 0, 0);
    proven_net_addr_t loop6 = proven_net_addr_loopback(PROVEN_NET_FAMILY_IPV6, 5004);

    // ---------------------------------------------------------------
    PROVEN_TEST_SECTION("refusals",
        "NULL pointers, closed sockets, unknown open_ex flags, wrong families, non-multicast groups, oversized buffers, and DSCP past 63.",
        "");
    // ---------------------------------------------------------------
    {
        proven_net_udp_t closed = {0};
        proven_u8 got = 99;
        proven_size_t gs = 1, gr = 1;
        PROVEN_TEST_ASSERT(proven_net_udp_open_ex(proven_net_addr_any(PROVEN_NET_FAMILY_IPV4, 0), 0x2u, &closed, NULL) == PROVEN_ERR_INVALID_ARG,
            "open_ex refuses unknown flags", "");
        PROVEN_TEST_ASSERT(proven_net_udp_open_ex(proven_net_addr_any(PROVEN_NET_FAMILY_IPV4, 0), 0, NULL, NULL) == PROVEN_ERR_INVALID_ARG,
            "open_ex refuses NULL out", "");
        PROVEN_TEST_ASSERT(proven_net_udp_set_broadcast(NULL, true) == PROVEN_ERR_INVALID_ARG &&
                           proven_net_udp_set_broadcast(&closed, true) == PROVEN_ERR_INVALID_STATE,
            "set_broadcast checks NULL and open", "");
        PROVEN_TEST_ASSERT(proven_net_udp_join_group(NULL, mcast4, 0) == PROVEN_ERR_INVALID_ARG &&
                           proven_net_udp_join_group(&closed, mcast4, 0) == PROVEN_ERR_INVALID_STATE &&
                           proven_net_udp_leave_group(NULL, mcast4, 0) == PROVEN_ERR_INVALID_ARG &&
                           proven_net_udp_leave_group(&closed, mcast4, 0) == PROVEN_ERR_INVALID_STATE,
            "join/leave check NULL and open", "");
        PROVEN_TEST_ASSERT(proven_net_udp_join_group(&u4, mcast6, 0) == PROVEN_ERR_INVALID_ARG &&
                           proven_net_udp_join_group(&u4, unicast4, 0) == PROVEN_ERR_INVALID_ARG &&
                           proven_net_udp_leave_group(&u4, unicast4, 0) == PROVEN_ERR_INVALID_ARG,
            "join/leave refuse wrong family and non-multicast address", "");
        PROVEN_TEST_ASSERT(proven_net_udp_set_multicast_ttl(NULL, 1) == PROVEN_ERR_INVALID_ARG &&
                           proven_net_udp_set_multicast_ttl(&closed, 1) == PROVEN_ERR_INVALID_STATE &&
                           proven_net_udp_set_multicast_loop(NULL, true) == PROVEN_ERR_INVALID_ARG &&
                           proven_net_udp_set_multicast_loop(&closed, true) == PROVEN_ERR_INVALID_STATE &&
                           proven_net_udp_set_multicast_iface(NULL, 0) == PROVEN_ERR_INVALID_ARG &&
                           proven_net_udp_set_multicast_iface(&closed, 0) == PROVEN_ERR_INVALID_STATE,
            "multicast setters check NULL and open", "");
        PROVEN_TEST_ASSERT(proven_net_udp_set_buffers(NULL, 4096, 4096, &gs, &gr) == PROVEN_ERR_INVALID_ARG &&
                           gs == 0 && gr == 0 &&
                           proven_net_udp_set_buffers(&closed, 4096, 4096, NULL, NULL) == PROVEN_ERR_INVALID_STATE &&
                           proven_net_udp_set_buffers(&u4, (proven_size_t)INT_MAX + 1u, 0, NULL, NULL) == PROVEN_ERR_INVALID_ARG,
            "set_buffers checks NULL, open, and INT_MAX bound", "");
        PROVEN_TEST_ASSERT(proven_net_udp_set_dscp(NULL, 40, unicast4, &got) == PROVEN_ERR_INVALID_ARG && got == 0 &&
                           proven_net_udp_set_dscp(&closed, 40, unicast4, NULL) == PROVEN_ERR_INVALID_STATE &&
                           proven_net_udp_set_dscp(&u4, 64, unicast4, &got) == PROVEN_ERR_INVALID_ARG && got == 0,
            "set_dscp checks NULL, open, and dscp <= 63", "");
        PROVEN_TEST_ASSERT(proven_net_udp_clear_dscp(NULL, unicast4) == PROVEN_ERR_INVALID_ARG &&
                           proven_net_udp_clear_dscp(&closed, unicast4) == PROVEN_ERR_INVALID_STATE,
            "clear_dscp checks NULL and open", "");
    }

    // ---------------------------------------------------------------
    PROVEN_TEST_SECTION("broadcast and buffers",
        "SO_BROADCAST toggles on IPv4; SO_SNDBUF/SO_RCVBUF accept sizes and report what the system granted.",
        "");
    // ---------------------------------------------------------------
    {
        PROVEN_TEST_ASSERT(proven_net_udp_set_broadcast(&u4, true) == PROVEN_OK &&
                           proven_net_udp_set_broadcast(&u4, false) == PROVEN_OK,
            "broadcast toggles on and off on IPv4", "");
        proven_size_t gs = 0, gr = 0, gs2 = 0, gr2 = 0;
        PROVEN_TEST_ASSERT(proven_net_udp_set_buffers(&u4, 65536, 65536, &gs, &gr) == PROVEN_OK && gs > 0 && gr > 0,
            "buffer sizes can be set and queried", "");
        PROVEN_TEST_ASSERT(proven_net_udp_set_buffers(&u4, 0, 0, &gs2, &gr2) == PROVEN_OK && gs2 > 0 && gr2 > 0,
            "zero leaves buffers unchanged and still reports current sizes", "");
        PROVEN_TEST_ASSERT(proven_net_udp_set_buffers(&u4, 32768, 32768, NULL, NULL) == PROVEN_OK,
            "buffer out-pointers may be NULL", "");
    }

    // ---------------------------------------------------------------
    PROVEN_TEST_SECTION("multicast options and Q3 reuse delivery",
        "Two IPv4 sockets opened with PROVEN_NET_UDP_REUSE_ADDR on one port both receive one multicast datagram when a route exists.",
        "Inspect open_bound (SO_REUSEADDR / SO_REUSEPORT) and proven_sys_net_udp_multicast_group.");
    // ---------------------------------------------------------------
    {
        PROVEN_TEST_ASSERT(proven_net_udp_set_multicast_ttl(&u4, 0) == PROVEN_OK &&
                           proven_net_udp_set_multicast_ttl(&u4, 1) == PROVEN_OK &&
                           proven_net_udp_set_multicast_ttl(&u4, 32) == PROVEN_OK &&
                           proven_net_udp_set_multicast_loop(&u4, false) == PROVEN_OK &&
                           proven_net_udp_set_multicast_loop(&u4, true) == PROVEN_OK &&
                           proven_net_udp_set_multicast_iface(&u4, 0) == PROVEN_OK,
            "IPv4 multicast TTL, loop, and default interface succeed", "");

        proven_net_udp_t r1 = {0}, r2 = {0}, tx = {0};
        proven_net_addr_t r1_at, r2_at;
        PROVEN_TEST_ASSERT(proven_net_udp_open_ex(proven_net_addr_any(PROVEN_NET_FAMILY_IPV4, 0),
                                                  PROVEN_NET_UDP_REUSE_ADDR, &r1, &r1_at) == PROVEN_OK && r1_at.port != 0,
            "first reusable receiver opens", "");
        PROVEN_TEST_ASSERT(proven_net_udp_open_ex(proven_net_addr_any(PROVEN_NET_FAMILY_IPV4, r1_at.port),
                                                  PROVEN_NET_UDP_REUSE_ADDR, &r2, &r2_at) == PROVEN_OK && r2_at.port == r1_at.port,
            "second reusable receiver binds the same port", "");

        proven_err_t j1 = proven_net_udp_join_group(&r1, mcast4, 0);
        if (is_mcast_skip_err(j1)) {
            PROVEN_TEST_INFO("SKIP: no IPv4 multicast route here (join error {}).", PROVEN_ARG((int)j1));
        } else {
            PROVEN_TEST_ASSERT(j1 == PROVEN_OK, "first receiver joins 239.255.79.1", "");
            PROVEN_TEST_ASSERT(proven_net_udp_join_group(&r2, mcast4, 0) == PROVEN_OK, "second receiver joins 239.255.79.1", "");
            PROVEN_TEST_ASSERT(proven_net_udp_open(proven_net_addr_any(PROVEN_NET_FAMILY_IPV4, 0), &tx, NULL) == PROVEN_OK,
                "sender opens", "");
            PROVEN_TEST_ASSERT(proven_net_udp_set_multicast_ttl(&tx, 1) == PROVEN_OK &&
                               proven_net_udp_set_multicast_loop(&tx, true) == PROVEN_OK,
                "sender configures TTL=1 and loop=true", "");

            proven_net_addr_t dest = mcast4;
            dest.port = r1_at.port;
            proven_err_t se = proven_net_udp_send_to(&tx, dest, mv("mcast-ok"), proven_net_deadline_in(2000));
            if (is_mcast_skip_err(se)) {
                PROVEN_TEST_INFO("SKIP: sending IPv4 multicast refused here (error {}).", PROVEN_ARG((int)se));
            } else {
                PROVEN_TEST_ASSERT(se == PROVEN_OK, "one multicast datagram sent", "");
                proven_byte_t b1[32], b2[32];
                proven_result_size_t g1 = proven_net_udp_recv_from(&r1, (proven_mem_mut_t){ b1, sizeof b1 }, NULL, proven_net_deadline_in(2000));
                proven_result_size_t g2 = proven_net_udp_recv_from(&r2, (proven_mem_mut_t){ b2, sizeof b2 }, NULL, proven_net_deadline_in(2000));
                PROVEN_TEST_ASSERT(g1.err == PROVEN_OK && g1.value == 8 && memcmp(b1, "mcast-ok", 8) == 0,
                    "first receiver gets the multicast datagram", "");
                PROVEN_TEST_ASSERT(g2.err == PROVEN_OK && g2.value == 8 && memcmp(b2, "mcast-ok", 8) == 0,
                    "second receiver gets the same multicast datagram", "");
            }
            PROVEN_TEST_ASSERT(proven_net_udp_leave_group(&r1, mcast4, 0) == PROVEN_OK &&
                               proven_net_udp_leave_group(&r2, mcast4, 0) == PROVEN_OK,
                "both receivers leave the group", "");
            (void)proven_net_udp_close(&tx);
        }
        (void)proven_net_udp_close(&r1);
        (void)proven_net_udp_close(&r2);
    }

    // ---------------------------------------------------------------
    PROVEN_TEST_SECTION("IPv6 options and multicast",
        "Broadcast is UNSUPPORTED on IPv6; multicast TTL/loop/iface and join/leave work where IPv6 multicast exists.",
        "");
    // ---------------------------------------------------------------
    {
        proven_net_udp_t u6 = {0};
        proven_err_t e6 = proven_net_udp_open(proven_net_addr_any(PROVEN_NET_FAMILY_IPV6, 0), &u6, NULL);
        if (e6 == PROVEN_ERR_UNSUPPORTED || e6 == PROVEN_ERR_PERMISSION || e6 == PROVEN_ERR_BUSY || e6 == PROVEN_ERR_IO) {
            PROVEN_TEST_INFO("SKIP: no IPv6 UDP socket here (error {}).", PROVEN_ARG((int)e6));
        } else {
            PROVEN_TEST_ASSERT(e6 == PROVEN_OK, "IPv6 UDP socket opens", "");
            PROVEN_TEST_ASSERT(proven_net_udp_set_broadcast(&u6, true) == PROVEN_ERR_UNSUPPORTED,
                "set_broadcast is UNSUPPORTED on IPv6", "");
            PROVEN_TEST_ASSERT(proven_net_udp_join_group(&u6, mcast4, 0) == PROVEN_ERR_INVALID_ARG,
                "IPv6 socket rejects IPv4 multicast group", "");
            PROVEN_TEST_ASSERT(proven_net_udp_set_multicast_ttl(&u6, 1) == PROVEN_OK &&
                               proven_net_udp_set_multicast_loop(&u6, true) == PROVEN_OK &&
                               proven_net_udp_set_multicast_iface(&u6, 0) == PROVEN_OK,
                "IPv6 multicast hop limit, loop, and default interface succeed", "");
            proven_err_t j6 = proven_net_udp_join_group(&u6, mcast6, 0);
            if (is_mcast_skip_err(j6)) {
                PROVEN_TEST_INFO("SKIP: no IPv6 multicast route here (join error {}).", PROVEN_ARG((int)j6));
            } else {
                PROVEN_TEST_ASSERT(j6 == PROVEN_OK && proven_net_udp_leave_group(&u6, mcast6, 0) == PROVEN_OK,
                    "IPv6 join_group and leave_group succeed", "");
            }
#if !defined(_WIN32) && !defined(_WIN64)
            proven_u8 got6 = 0;
            PROVEN_TEST_ASSERT(proven_net_udp_set_dscp(&u6, 46, loop6, &got6) == PROVEN_OK && got6 == 46 &&
                               proven_net_udp_clear_dscp(&u6, loop6) == PROVEN_OK,
                "POSIX IPv6 set_dscp reports 46 and clear_dscp is OK", "");
#else
            (void)loop6;
#endif
            (void)proven_net_udp_close(&u6);
        }
    }

    // ---------------------------------------------------------------
    PROVEN_TEST_SECTION("DSCP and clear_dscp",
        "POSIX marks the socket via IP_TOS/IPV6_TCLASS; Windows uses qWAVE per routable unicast destination with fallback and a 32-slot cap.",
        "");
    // ---------------------------------------------------------------
    {
#if defined(_WIN32) || defined(_WIN64)
        proven_u8 got = 99;
        PROVEN_TEST_ASSERT(proven_net_udp_set_dscp(&u4, 46, loop6, &got) == PROVEN_ERR_INVALID_ARG && got == 0,
            "Windows rejects wrong-family destination", "");
        proven_err_t el = proven_net_udp_set_dscp(&u4, 46, loop4, &got);
        PROVEN_TEST_ASSERT((el == PROVEN_ERR_UNSUPPORTED || el == PROVEN_ERR_PERMISSION) && got == 0,
            "Windows refuses loopback destination (UNSUPPORTED or PERMISSION)", "");
        if (el == PROVEN_ERR_PERMISSION) {
            PROVEN_TEST_INFO("SKIP: qWAVE handle refused in this logon (non-interactive standard user?).");
        } else {
            got = 99;
            PROVEN_TEST_ASSERT(proven_net_udp_set_dscp(&u4, 46, bcast4, &got) == PROVEN_ERR_UNSUPPORTED && got == 0,
                "Windows refuses broadcast destination", "");
            got = 99;
            proven_net_addr_t mdest = mcast4; mdest.port = 5004;
            PROVEN_TEST_ASSERT(proven_net_udp_set_dscp(&u4, 46, mdest, &got) == PROVEN_ERR_UNSUPPORTED && got == 0,
                "Windows refuses multicast destination", "");

            proven_err_t eu = proven_net_udp_set_dscp(&u4, 46, unicast4, &got);
            if (eu == PROVEN_ERR_UNSUPPORTED || eu == PROVEN_ERR_PERMISSION) {
                PROVEN_TEST_INFO("SKIP: Windows live qWAVE unicast probe unavailable here (error {}).", PROVEN_ARG((int)eu));
            } else {
                PROVEN_TEST_ASSERT(eu == PROVEN_OK && (got == 46 || got == 40),
                    "Windows routable unicast returns 46 (elevated) or 40 (standard user)", "");

                /* Force the no-rights fallback and check every tie-to-lower boundary. */
                static const struct { proven_u8 ask, want; } map[] = {
                    { 0, 0 }, { 4, 0 }, { 5, 8 }, { 24, 8 },
                    { 25, 40 }, { 46, 40 }, { 48, 40 }, { 49, 56 }, { 63, 56 }
                };
                proven_net_udp_dscp_fallback_for_test_(true);
                for (proven_size_t i = 0; i < sizeof map / sizeof map[0]; ++i) {
                    proven_u8 g = 99;
                    proven_err_t fe = proven_net_udp_set_dscp(&u4, map[i].ask, unicast4, &g);
                    if (fe != PROVEN_OK || g != map[i].want) {
                        proven_net_udp_dscp_fallback_for_test_(false);
                        PROVEN_TEST_ASSERT(false, "fallback mapping matches nearest traffic type (tie -> lower)", "");
                    }
                }
                proven_net_udp_dscp_fallback_for_test_(false);

                PROVEN_TEST_ASSERT(proven_net_udp_clear_dscp(&u4, unicast4) == PROVEN_OK &&
                                   proven_net_udp_clear_dscp(&u4, unicast4) == PROVEN_OK,
                    "clear_dscp removes a flow and is idempotent", "");

                /* Fill all 32 inline slots, confirm 33rd is NO_SPACE, clear one, confirm 33rd fits. */
                for (proven_u16 i = 0; i < (proven_u16)PROVEN_NET_UDP_DSCP_MAX; ++i) {
                    proven_net_addr_t d = proven_net_addr_ipv4(192, 0, 2, 1, (proven_u16)(5001u + i));
                    PROVEN_TEST_ASSERT(proven_net_udp_set_dscp(&u4, 40, d, NULL) == PROVEN_OK,
                        "filling inline DSCP slot succeeds", "");
                }
                proven_net_addr_t d_extra = proven_net_addr_ipv4(192, 0, 2, 1, 5033);
                proven_net_addr_t d_first = proven_net_addr_ipv4(192, 0, 2, 1, 5001);
                PROVEN_TEST_ASSERT(proven_net_udp_set_dscp(&u4, 40, d_extra, NULL) == PROVEN_ERR_NO_SPACE,
                    "33rd destination returns PROVEN_ERR_NO_SPACE", "");
                PROVEN_TEST_ASSERT(proven_net_udp_clear_dscp(&u4, d_first) == PROVEN_OK,
                    "clear_dscp frees one slot", "");
                PROVEN_TEST_ASSERT(proven_net_udp_set_dscp(&u4, 40, d_extra, NULL) == PROVEN_OK,
                    "33rd destination succeeds after freeing a slot", "");
            }
        }
#else
        (void)bcast4;
        static const proven_u8 vals[] = { 0, 8, 40, 46, 56, 63 };
        for (proven_size_t i = 0; i < sizeof vals / sizeof vals[0]; ++i) {
            proven_u8 got = 99;
            PROVEN_TEST_ASSERT(proven_net_udp_set_dscp(&u4, vals[i], unicast4, &got) == PROVEN_OK && got == vals[i],
                "POSIX set_dscp accepts 0..63 and reports the requested mark", "");
        }
        PROVEN_TEST_ASSERT(proven_net_udp_set_dscp(&u4, 46, unicast4, NULL) == PROVEN_OK &&
                           proven_net_udp_clear_dscp(&u4, unicast4) == PROVEN_OK,
            "got may be NULL and clear_dscp is a no-op returning PROVEN_OK", "");

        /* Loopback exchange still works after DSCP marking. */
        proven_net_udp_t rx;
        proven_net_addr_t rx_at;
        PROVEN_TEST_ASSERT(proven_net_udp_open(proven_net_addr_loopback(PROVEN_NET_FAMILY_IPV4, 0), &rx, &rx_at) == PROVEN_OK,
            "loopback receiver opens", "");
        PROVEN_TEST_ASSERT(proven_net_udp_send_to(&u4, rx_at, mv("dscp"), proven_net_deadline_in(2000)) == PROVEN_OK,
            "send after set_dscp succeeds", "");
        proven_byte_t buf[16];
        proven_result_size_t r = proven_net_udp_recv_from(&rx, (proven_mem_mut_t){ buf, sizeof buf }, NULL, proven_net_deadline_in(2000));
        PROVEN_TEST_ASSERT(r.err == PROVEN_OK && r.value == 4 && memcmp(buf, "dscp", 4) == 0,
            "loopback datagram arrives intact after set_dscp", "");
        (void)proven_net_udp_close(&rx);
        (void)loop4;
#endif
    }

    PROVEN_TEST_ASSERT(proven_net_udp_close(&u4) == PROVEN_OK, "socket closes cleanly (releasing any qWAVE flows)", "");
    PROVEN_TEST_PASS("UDP socket options behave as documented.");
    return 0;
}
