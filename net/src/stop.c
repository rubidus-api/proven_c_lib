/* SPDX-License-Identifier: MIT */
#include "proven/stop.h"

#if !defined(PROVEN_FREESTANDING) && !defined(PROVEN_NO_NET)

#include "proven_internal_loop.h"
#include "../platform/proven_sys_stop.h"
#include <stdatomic.h>

_Static_assert(PROVEN_STOP_INTERRUPT == PROVEN_SYS_STOP_INTERRUPT && PROVEN_STOP_TERMINATE == PROVEN_SYS_STOP_TERMINATE && PROVEN_STOP_HANGUP == PROVEN_SYS_STOP_HANGUP, "one set of kinds");

/* There is one at a time, so there is one, in place: it outlives the loop's last word about it. `used` is
 * from create until that word (by socket) or the return of the last post (by calls). */
struct proven_stop_watch {
    proven_loop_t *loop;
    proven_stop_fn fn;
    void *ctx;
    bool live;                     /* not destroyed: the loop's thread only */
    proven_net_conn_t conn;
    proven_loop_sock_t sock;
    proven_byte_t buf[16];
    atomic_uint asked;             /* by calls: kinds told of and not yet delivered */
    atomic_uint posts;             /* by calls: posts not yet run */
};
static proven_stop_watch_t g_watch;
static atomic_flag g_used = ATOMIC_FLAG_INIT;

static void stop_tell(proven_stop_watch_t *w, unsigned kind) {
    if (w->live && (kind == PROVEN_STOP_INTERRUPT || kind == PROVEN_STOP_TERMINATE || kind == PROVEN_STOP_HANGUP)) w->fn(w->ctx, (proven_stop_kind_t)kind);
}

// -----------------------------------------------------------------------------
// By a socket (POSIX)
// -----------------------------------------------------------------------------

static void stop_received(void *ctx, proven_err_t err, proven_size_t n) {
    proven_stop_watch_t *w = ctx;
    if (err != PROVEN_OK || !w->live) return;
    proven_byte_t got[sizeof w->buf];
    for (proven_size_t i = 0; i < n; ++i) got[i] = w->buf[i];
    /* Armed before the calls: fn may destroy the watch, which then closes the socket. */
    (void)proven_loop_recv(w->loop, &w->sock, (proven_mem_mut_t){ .ptr = w->buf, .size = sizeof w->buf });
    for (proven_size_t i = 0; i < n; ++i) stop_tell(w, got[i]);
}

static void stop_closed(void *ctx) {
    proven_stop_watch_t *w = ctx;
    (void)proven_net_close(&w->conn);
    atomic_flag_clear(&g_used);
}

static const proven_loop_sock_fns_t stop_fns = { .received = stop_received, .closed = stop_closed };

// -----------------------------------------------------------------------------
// By calls from a thread of the system's (Windows)
// -----------------------------------------------------------------------------

static void stop_posted(void *ctx) {
    proven_stop_watch_t *w = ctx;
    const unsigned asked = atomic_exchange(&w->asked, 0);
    for (unsigned kind = 1; kind <= PROVEN_STOP_HANGUP; kind <<= 1) if (asked & kind) stop_tell(w, kind);
    if (atomic_fetch_sub(&w->posts, 1) == 1 && !w->live) atomic_flag_clear(&g_used);
}

static bool stop_called(void *ctx, unsigned kind) {
    proven_stop_watch_t *w = ctx;
    atomic_fetch_or(&w->asked, kind);
    atomic_fetch_add(&w->posts, 1);
    if (proven_loop_post(w->loop, stop_posted, w) == PROVEN_OK) return true;
    atomic_fetch_sub(&w->posts, 1);
    return false;                  /* no memory to tell the loop: not taken, the system's way then */
}

// -----------------------------------------------------------------------------

proven_err_t proven_stop_watch_create(proven_loop_t *loop, unsigned kinds, proven_stop_fn fn, void *ctx, proven_stop_watch_t **out) {
    if (out) *out = (void *)0;
    if (!loop || !fn || !out || kinds == 0 || (kinds & ~7u) != 0) return PROVEN_ERR_INVALID_ARG;
    if (atomic_flag_test_and_set(&g_used)) return PROVEN_ERR_BUSY;
    proven_stop_watch_t *w = &g_watch;
    w->loop = loop; w->fn = fn; w->ctx = ctx; w->live = true;
    atomic_store(&w->asked, 0);
    atomic_store(&w->posts, 0);
    proven_uintptr_t fd = 0;
    uintptr_t raw = 0;
    const proven_sys_stop_result_t r = proven_sys_stop_begin(kinds, stop_called, w, &raw);
    fd = (proven_uintptr_t)raw;
    if (r != PROVEN_SYS_STOP_OK) {
        w->live = false;
        atomic_flag_clear(&g_used);
        return r == PROVEN_SYS_STOP_BUSY ? PROVEN_ERR_BUSY : PROVEN_ERR_IO;
    }
    if (proven_sys_stop_by_socket()) {
        w->conn = (proven_net_conn_t){ .internal = { .handle = fd, .open = true } };
        proven_err_t e = proven_loop_attach(loop, &w->sock, &w->conn, &stop_fns, w);
        if (e != PROVEN_OK) {
            proven_sys_stop_end();
            (void)proven_net_close(&w->conn);
            w->live = false;
            atomic_flag_clear(&g_used);
            return e;
        }
        e = proven_loop_recv(loop, &w->sock, (proven_mem_mut_t){ .ptr = w->buf, .size = sizeof w->buf });
        if (e != PROVEN_OK) {
            proven_stop_watch_destroy(w);
            return e;
        }
    }
    *out = w;
    return PROVEN_OK;
}

void proven_stop_watch_destroy(proven_stop_watch_t *w) {
    if (!w || !w->live) return;
    w->live = false;
    proven_sys_stop_end();         /* no call begins after this, and none is running */
    if (proven_sys_stop_by_socket()) proven_loop_close(w->loop, &w->sock);
    /* A post that waits clears `used` when it runs; with none it is over now. */
    else if (atomic_load(&w->posts) == 0) atomic_flag_clear(&g_used);
}

#endif
