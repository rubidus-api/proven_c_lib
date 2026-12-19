/* SPDX-License-Identifier: MIT */
#include "proven.h"
#include "proven_test.h"
#include <string.h>

typedef struct {
    proven_allocator_t base;
    proven_size_t calls;
    proven_size_t live;
    proven_size_t fail_at;
} oom_ctx_t;

static proven_result_mem_mut_t oom_alloc(void *raw, proven_size_t size, proven_size_t align) {
    oom_ctx_t *c = (oom_ctx_t *)raw;
    c->calls++;
    if (c->fail_at > 0 && c->calls == c->fail_at) {
        return (proven_result_mem_mut_t){ .err = PROVEN_ERR_NOMEM, .value = {0} };
    }
    proven_result_mem_mut_t r = c->base.alloc_fn(c->base.ctx, size, align);
    if (proven_is_ok(r.err)) c->live++;
    return r;
}

static proven_result_mem_mut_t oom_realloc(void *raw, void *old_ptr, proven_size_t old_size,
                                           proven_size_t new_size, proven_size_t align) {
    oom_ctx_t *c = (oom_ctx_t *)raw;
    if (new_size == 0) {
        proven_result_mem_mut_t r = c->base.realloc_fn(c->base.ctx, old_ptr, old_size, 0, align);
        if (proven_is_ok(r.err) && old_ptr) c->live--;
        return r;
    }
    c->calls++;
    if (c->fail_at > 0 && c->calls == c->fail_at) {
        return (proven_result_mem_mut_t){ .err = PROVEN_ERR_NOMEM, .value = {0} };
    }
    return c->base.realloc_fn(c->base.ctx, old_ptr, old_size, new_size, align);
}

static void oom_free(void *raw, void *ptr) {
    oom_ctx_t *c = (oom_ctx_t *)raw;
    if (!ptr) return;
    c->base.free_fn(c->base.ctx, ptr);
    if (c->live > 0) c->live--;
}

static proven_allocator_t make_oom_alloc(oom_ctx_t *ctx) {
    return (proven_allocator_t){
        .ctx = ctx,
        .alloc_fn = oom_alloc,
        .realloc_fn = oom_realloc,
        .free_fn = oom_free
    };
}

static bool is_valid_utf8(const char *s, proven_size_t len) {
    const unsigned char *p = (const unsigned char *)s;
    proven_size_t i = 0;
    while (i < len) {
        unsigned char b0 = p[i];
        if (b0 < 0x80u) {
            i++;
            continue;
        }
        if (b0 >= 0xC2u && b0 <= 0xDFu) {
            if (i + 1 >= len) return false;
            if ((p[i + 1] & 0xC0u) != 0x80u) return false;
            i += 2;
        } else if (b0 >= 0xE0u && b0 <= 0xEFu) {
            if (i + 2 >= len) return false;
            unsigned char b1 = p[i + 1], b2 = p[i + 2];
            if ((b1 & 0xC0u) != 0x80u || (b2 & 0xC0u) != 0x80u) return false;
            if (b0 == 0xE0u && b1 < 0xA0u) return false; /* overlong */
            if (b0 == 0xEDu && b1 >= 0xA0u) return false; /* UTF-16 surrogate */
            i += 3;
        } else if (b0 >= 0xF0u && b0 <= 0xF4u) {
            if (i + 3 >= len) return false;
            unsigned char b1 = p[i + 1], b2 = p[i + 2], b3 = p[i + 3];
            if ((b1 & 0xC0u) != 0x80u || (b2 & 0xC0u) != 0x80u || (b3 & 0xC0u) != 0x80u) return false;
            if (b0 == 0xF0u && b1 < 0x90u) return false; /* overlong */
            if (b0 == 0xF4u && b1 >= 0x90u) return false; /* > U+10FFFF */
            i += 4;
        } else {
            return false;
        }
    }
    return true;
}

static bool is_loopback_addr(const proven_net_addr_t *a) {
    if (a->family == PROVEN_NET_FAMILY_IPV4) {
        return a->ip[0] == 127 && a->ip[1] == 0 && a->ip[2] == 0 && a->ip[3] == 1;
    }
    if (a->family == PROVEN_NET_FAMILY_IPV6) {
        for (int i = 0; i < 15; ++i) {
            if (a->ip[i] != 0) return false;
        }
        return a->ip[15] == 1;
    }
    return false;
}

static bool is_ipv6_link_local(const proven_net_addr_t *a) {
    return a->family == PROVEN_NET_FAMILY_IPV6 && a->ip[0] == 0xFEu && (a->ip[1] & 0xC0u) == 0x80u;
}

int main(void) {
    PROVEN_TEST_SUITE("net: local network interfaces",
        "Verify RFC-0079 phase 2: proven_net_interfaces enumerates IPv4 and IPv6 addresses with NUL-terminated UTF-8 names, port 0, consistent netmask/broadcast/flags, loopback presence, multicast interface index integration, and clean OOM rollback.",
        "Inspect proven_net_interfaces in net/src/net.c and proven_sys_net_interfaces in net/platform/proven_sys_net.c.");

    proven_allocator_t heap = proven_heap_allocator();

    PROVEN_TEST_SECTION("refusals", "Invalid arguments and NULL free must be rejected cleanly.", "Check validation at the top of proven_net_interfaces and proven_net_interfaces_free.");
    {
        proven_net_iface_t *list = (proven_net_iface_t *)1;
        proven_size_t count = 99;
        proven_allocator_t bad = {0};

        PROVEN_TEST_ASSERT(proven_net_interfaces(bad, &list, &count) == PROVEN_ERR_INVALID_ARG,
                           "invalid allocator refused", "");
        PROVEN_TEST_ASSERT(list == NULL && count == 0, "out parameters cleared on invalid allocator", "");

        PROVEN_TEST_ASSERT(proven_net_interfaces(heap, NULL, &count) == PROVEN_ERR_INVALID_ARG,
                           "NULL out refused", "");
        PROVEN_TEST_ASSERT(proven_net_interfaces(heap, &list, NULL) == PROVEN_ERR_INVALID_ARG,
                           "NULL count refused", "");

        proven_net_interfaces_free(heap, NULL, 0);
        proven_net_interfaces_free(bad, NULL, 0);
    }

    PROVEN_TEST_SECTION("enumeration and invariants", "Every returned entry has valid UTF-8 name, port 0, coherent mask/broadcast/flags, and loopback is present.", "Check PAL mapping in proven_sys_net_interfaces.");
    {
        oom_ctx_t ctx = { .base = heap, .calls = 0, .live = 0, .fail_at = 0 };
        proven_allocator_t alloc = make_oom_alloc(&ctx);
        proven_net_iface_t *list = NULL;
        proven_size_t count = 0;

        proven_err_t err = proven_net_interfaces(alloc, &list, &count);
        PROVEN_TEST_ASSERT(err == PROVEN_OK, "enumeration succeeds", "");
        PROVEN_TEST_ASSERT(count > 0 && list != NULL, "at least one interface address exists", "");

        bool saw_up_loopback = false;
        bool saw_loopback_ip = false;
        proven_u32 mcast_iface = 0;
        proven_u32 mcast_loop_fallback = 0;
        proven_size_t v4_bcast_count = 0;

        for (proven_size_t i = 0; i < count; ++i) {
            const proven_net_iface_t *e = &list[i];
            const void *nul = memchr(e->name, '\0', sizeof e->name);
            PROVEN_TEST_ASSERT(nul != NULL, "interface name is NUL-terminated", "");
            proven_size_t nlen = (proven_size_t)((const char *)nul - e->name);
            PROVEN_TEST_ASSERT(is_valid_utf8(e->name, nlen), "interface name is valid UTF-8", "");

            PROVEN_TEST_ASSERT(e->addr.family == PROVEN_NET_FAMILY_IPV4 || e->addr.family == PROVEN_NET_FAMILY_IPV6,
                               "address family is IPv4 or IPv6", "");
            PROVEN_TEST_ASSERT(e->addr.port == 0, "address port is 0", "");

            if (e->netmask.family != PROVEN_NET_FAMILY_NONE) {
                PROVEN_TEST_ASSERT(e->netmask.family == e->addr.family, "netmask family matches address family", "");
                PROVEN_TEST_ASSERT(e->netmask.port == 0, "netmask port is 0", "");
            }

            if (e->broadcast.family != PROVEN_NET_FAMILY_NONE) {
                PROVEN_TEST_ASSERT(e->addr.family == PROVEN_NET_FAMILY_IPV4, "broadcast only on IPv4", "");
                PROVEN_TEST_ASSERT(e->broadcast.family == PROVEN_NET_FAMILY_IPV4, "broadcast family is IPv4", "");
                PROVEN_TEST_ASSERT(e->broadcast.port == 0, "broadcast port is 0", "");
                PROVEN_TEST_ASSERT((e->flags & PROVEN_NET_IF_BROADCAST) != 0, "broadcast flag matches field", "");
                v4_bcast_count++;
            }

            if (is_ipv6_link_local(&e->addr)) {
                PROVEN_TEST_ASSERT(e->addr.scope_id != 0, "IPv6 link-local has nonzero scope_id", "");
            }

            if ((e->flags & (PROVEN_NET_IF_UP | PROVEN_NET_IF_LOOPBACK)) == (PROVEN_NET_IF_UP | PROVEN_NET_IF_LOOPBACK)) {
                saw_up_loopback = true;
                if (is_loopback_addr(&e->addr)) saw_loopback_ip = true;
            }

            if (e->addr.family == PROVEN_NET_FAMILY_IPV4 &&
                (e->flags & (PROVEN_NET_IF_UP | PROVEN_NET_IF_MULTICAST)) == (PROVEN_NET_IF_UP | PROVEN_NET_IF_MULTICAST) &&
                e->index != 0) {
                if ((e->flags & PROVEN_NET_IF_LOOPBACK) == 0 && mcast_iface == 0) {
                    mcast_iface = e->index;
                } else if (mcast_loop_fallback == 0) {
                    mcast_loop_fallback = e->index;
                }
            }

#if defined(_WIN32) || defined(_WIN64)
            PROVEN_TEST_INFO("if[{}] idx={} fam={} flags={} name={}",
                             PROVEN_ARG(i), PROVEN_ARG(e->index),
                             PROVEN_ARG((unsigned)e->addr.family), PROVEN_ARG(e->flags),
                             PROVEN_ARG(e->name));
#endif
        }

        PROVEN_TEST_INFO("count={} v4_bcast={} mcast_iface={}",
                         PROVEN_ARG(count), PROVEN_ARG(v4_bcast_count),
                         PROVEN_ARG(mcast_iface ? mcast_iface : mcast_loop_fallback));

        PROVEN_TEST_ASSERT(saw_up_loopback, "UP|LOOPBACK interface present", "");
        PROVEN_TEST_ASSERT(saw_loopback_ip, "loopback address (127.0.0.1 or ::1) present", "");

        proven_u32 chosen = mcast_iface ? mcast_iface : mcast_loop_fallback;
        if (chosen != 0) {
            proven_net_udp_t udp;
            err = proven_net_udp_open(proven_net_addr_any(PROVEN_NET_FAMILY_IPV4, 0), &udp, NULL);
            if (err == PROVEN_OK) {
                PROVEN_TEST_ASSERT(proven_net_udp_set_multicast_iface(&udp, chosen) == PROVEN_OK,
                                   "multicast outgoing interface accepts enumerated index", "");
                PROVEN_TEST_ASSERT(proven_net_udp_close(&udp) == PROVEN_OK, "udp socket closed", "");
            }
        }

        proven_net_interfaces_free(alloc, list, count);
        PROVEN_TEST_ASSERT(ctx.live == 0, "all allocations freed after enumeration", "");
    }

    PROVEN_TEST_SECTION("OOM sweep", "Failing every allocation point returns PROVEN_ERR_NOMEM with zero leaks.", "Check collector and Windows scratch buffer cleanup.");
    {
        oom_ctx_t ctx = { .base = heap, .calls = 0, .live = 0, .fail_at = 0 };
        proven_allocator_t alloc = make_oom_alloc(&ctx);
        proven_net_iface_t *list = NULL;
        proven_size_t count = 0;

        PROVEN_TEST_ASSERT(proven_net_interfaces(alloc, &list, &count) == PROVEN_OK, "baseline succeeds", "");
        proven_size_t total_calls = ctx.calls;
        proven_net_interfaces_free(alloc, list, count);
        PROVEN_TEST_ASSERT(ctx.live == 0, "baseline freed cleanly", "");
        PROVEN_TEST_ASSERT(total_calls >= 1, "at least one allocation occurred", "");

        for (proven_size_t k = 1; k <= total_calls; ++k) {
            ctx = (oom_ctx_t){ .base = heap, .calls = 0, .live = 0, .fail_at = k };
            list = (proven_net_iface_t *)1;
            count = 77;
            proven_err_t err = proven_net_interfaces(alloc, &list, &count);
            PROVEN_TEST_ASSERT(err == PROVEN_ERR_NOMEM, "failed allocation returns PROVEN_ERR_NOMEM", "");
            PROVEN_TEST_ASSERT(list == NULL && count == 0, "out parameters cleared on OOM", "");
            PROVEN_TEST_ASSERT(ctx.live == 0, "no live allocation leaked on OOM", "");
        }

        ctx = (oom_ctx_t){ .base = heap, .calls = 0, .live = 0, .fail_at = 0 };
        PROVEN_TEST_ASSERT(proven_net_interfaces(alloc, &list, &count) == PROVEN_OK, "recovery call succeeds", "");
        proven_net_interfaces_free(alloc, list, count);
        PROVEN_TEST_ASSERT(ctx.live == 0, "recovery freed cleanly", "");
        PROVEN_TEST_INFO("oom_points={}", PROVEN_ARG(total_calls));
    }

    PROVEN_TEST_PASS("local network interface enumeration and OOM handling passed.");
    return 0;
}
