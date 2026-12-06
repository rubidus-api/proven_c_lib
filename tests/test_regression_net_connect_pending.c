/* SPDX-License-Identifier: MIT */
#include "proven.h"
#include "proven_test.h"
#include <stdio.h>

/*
 * A connect that is under way is not a connection: on Windows proven_net_connect_finish said it was when
 * it was called early, and a selector was not told that it failed. A loopback port nobody listens on takes
 * Windows two seconds to refuse; elsewhere it is refused at once, and the test says little.
 */

#ifndef PROVEN_NO_NET

static proven_net_addr_t closed_port(proven_net_family_t family) {
    proven_net_listener_t l;
    proven_net_addr_t at;
    PROVEN_TEST_ASSERT(proven_net_listen(proven_net_addr_loopback(family, 0), 1, &l, &at) == PROVEN_OK, "a port", "");
    (void)proven_net_listener_close(&l);
    return at;
}

int main(void) {
    PROVEN_TEST_SUITE("a connect under way", "It is not finished until it is; how it ends is reported to a selector, whether finish was asked early or not.",
        "Inspect proven_sys_net_connect_result and proven_sys_net_evt_arm in net/platform/proven_sys_net.c.");
    proven_net_listener_t l;
    proven_net_addr_t at;
    PROVEN_TEST_ASSERT(proven_net_listen(proven_net_addr_loopback(PROVEN_NET_FAMILY_IPV4, 0), 64, &l, &at) == PROVEN_OK, "a listener", "");

    PROVEN_TEST_SECTION("refused", "Nobody listens: asked early, then waited for in a selector.", "Above.");
    for (int early = 0; early < 2; ++early) {
        proven_net_conn_t c = { 0 };
        proven_err_t e = proven_net_connect_start(closed_port(PROVEN_NET_FAMILY_IPV4), &c);
        PROVEN_TEST_ASSERT(e == PROVEN_ERR_AGAIN || e == PROVEN_ERR_REFUSED, "it is under way, or refused already", "");
        if (e == PROVEN_ERR_AGAIN && early) {
            e = proven_net_connect_finish(&c);
            PROVEN_TEST_ASSERT(e == PROVEN_ERR_AGAIN || e == PROVEN_ERR_REFUSED, "asked early it is not connected", "");
        }
        if (e != PROVEN_ERR_AGAIN) continue;
        proven_net_selector_t *sel = NULL;
        PROVEN_TEST_ASSERT(proven_net_selector_create(proven_heap_allocator(), &sel) == PROVEN_OK &&
                           proven_net_selector_add(sel, proven_net_conn_handle(&c), PROVEN_NET_WRITABLE, &c) == PROVEN_OK, "a selector that watches it", "");
        proven_net_ready_t ev[2];
        proven_size_t n = 0;
        const proven_net_deadline_t until = proven_net_deadline_in(30000);
        while (n == 0 && proven_time_monotonic_now() < until) (void)proven_net_selector_wait(sel, ev, 2, until, &n);
        PROVEN_TEST_ASSERT(n == 1, "is told", "");
        PROVEN_TEST_ASSERT(proven_net_selector_remove(sel, proven_net_conn_handle(&c)) == PROVEN_OK, "taken out", "");
        PROVEN_TEST_ASSERT(proven_net_connect_finish(&c) == PROVEN_ERR_REFUSED && !proven_net_conn_is_open(&c), "that it was refused", "");
        proven_net_selector_destroy(sel);
    }

    PROVEN_TEST_SECTION("made", "Somebody listens: never failed, and at last connected.", "Above.");
    for (int i = 0; i < 20; ++i) {
        proven_net_conn_t c = { 0 }, s = { 0 };
        proven_err_t e = proven_net_connect_start(at, &c);
        const proven_net_deadline_t until = proven_net_deadline_in(30000);
        while (e == PROVEN_ERR_AGAIN && proven_time_monotonic_now() < until) e = proven_net_connect_finish(&c);
        PROVEN_TEST_ASSERT(e == PROVEN_OK, "connected, by asking alone", "");
        PROVEN_TEST_ASSERT(proven_net_accept(&l, proven_net_deadline_in(30000), &s, NULL) == PROVEN_OK, "accepted", "");
        const proven_byte_t b = 7;
        proven_byte_t r = 0;
        PROVEN_TEST_ASSERT(proven_net_write_all(&c, (proven_mem_view_t){ &b, 1 }, proven_net_deadline_in(30000)).err == PROVEN_OK &&
                           proven_net_read(&s, (proven_mem_mut_t){ &r, 1 }, proven_net_deadline_in(30000)).value == 1 && r == 7, "and it carries", "");
        PROVEN_TEST_ASSERT(proven_net_connect_finish(&c) == PROVEN_OK, "finish of a connection says so again", "");
        (void)proven_net_close(&c);
        (void)proven_net_close(&s);
    }

    PROVEN_TEST_SECTION("all at once", "The blocking call, refused and made.", "Above.");
    proven_net_conn_t c = { 0 };
    PROVEN_TEST_ASSERT(proven_net_connect(closed_port(PROVEN_NET_FAMILY_IPV4), proven_net_deadline_in(30000), &c) == PROVEN_ERR_REFUSED && !proven_net_conn_is_open(&c), "refused", "");
    PROVEN_TEST_ASSERT(proven_net_connect(at, proven_net_deadline_in(30000), &c) == PROVEN_OK && proven_net_close(&c) == PROVEN_OK, "made", "");
    (void)proven_net_listener_close(&l);
    PROVEN_TEST_PASS("a connect under way is not taken for a connection, and its end is reported.");
    return 0;
}

#else
int main(void) {
    PROVEN_TEST_SUITE("a connect under way", "Built with PROVEN_NO_NET: nothing to test.", "");
    PROVEN_TEST_PASS("skipped");
    return 0;
}
#endif
