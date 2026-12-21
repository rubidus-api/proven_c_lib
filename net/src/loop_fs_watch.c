/* SPDX-License-Identifier: MIT */
#if !defined(PROVEN_FREESTANDING) && !defined(PROVEN_NO_NET) && \
    defined(__has_include) && __has_include("proven/fs_watch.h")

#include "proven/loop_fs_watch.h"
#include "proven_internal_loop.h"
#include <stddef.h>

/* Matching internal hooks from fs/src/fs_watch.c (no private fs/ header included here). */
extern bool proven_fs_watch_loop_claim_(proven_fs_watch_t *watch);
extern void proven_fs_watch_loop_release_(proven_fs_watch_t *watch);
extern bool proven_fs_watch_has_buffered_(const proven_fs_watch_t *watch);
extern int proven_fs_watch_fd_(const proven_fs_watch_t *watch);
extern proven_uintptr_t proven_fs_watch_win_handle_(const proven_fs_watch_t *watch);
extern proven_err_t proven_fs_watch_win_take_initial_(proven_fs_watch_t *watch);
extern int proven_fs_watch_win_arm_(proven_fs_watch_t *watch);
extern void proven_fs_watch_win_complete_(proven_fs_watch_t *watch, proven_u32 bytes, bool failed);
extern void proven_fs_watch_win_cancel_(proven_fs_watch_t *watch);

typedef struct loop_fs_watch_slot {
    proven_loop_watch_t base;
    proven_fs_watch_t *watch;
    const proven_loop_fs_watch_fns_t *fns;
    void *user_ctx;
} loop_fs_watch_slot_t;

_Static_assert(sizeof(loop_fs_watch_slot_t) <= sizeof(proven_loop_fs_watch_t),
               "proven_loop_fs_watch_t holds loop_fs_watch_slot_t");
_Static_assert(_Alignof(loop_fs_watch_slot_t) <= _Alignof(proven_loop_fs_watch_t),
               "and is aligned for it");

static bool lfw_has_buffered(void *ctx) {
    loop_fs_watch_slot_t *s = (loop_fs_watch_slot_t *)ctx;
    return proven_fs_watch_has_buffered_(s->watch);
}

static void lfw_ready(void *ctx) {
    loop_fs_watch_slot_t *s = (loop_fs_watch_slot_t *)ctx;
    if (s->fns && s->fns->ready) s->fns->ready(s->user_ctx);
}

static void lfw_closed(void *ctx) {
    loop_fs_watch_slot_t *s = (loop_fs_watch_slot_t *)ctx;
    proven_fs_watch_t *w = s->watch;
    const proven_loop_fs_watch_fns_t *fns = s->fns;
    void *uctx = s->user_ctx;
    s->watch = (void *)0;
    proven_fs_watch_loop_release_(w);
    if (fns && fns->closed) fns->closed(uctx);
}

static int lfw_win_arm(void *ctx) {
    loop_fs_watch_slot_t *s = (loop_fs_watch_slot_t *)ctx;
    return proven_fs_watch_win_arm_(s->watch);
}

static void lfw_win_complete(void *ctx, proven_u32 bytes, bool failed) {
    loop_fs_watch_slot_t *s = (loop_fs_watch_slot_t *)ctx;
    proven_fs_watch_win_complete_(s->watch, bytes, failed);
}

static void lfw_win_cancel(void *ctx) {
    loop_fs_watch_slot_t *s = (loop_fs_watch_slot_t *)ctx;
    proven_fs_watch_win_cancel_(s->watch);
}

static const proven_loop_watch_ops_t g_lfw_ops = {
    .has_buffered = lfw_has_buffered,
    .ready = lfw_ready,
    .closed = lfw_closed,
    .win_arm = lfw_win_arm,
    .win_complete = lfw_win_complete,
    .win_cancel = lfw_win_cancel,
};

proven_err_t proven_loop_fs_watch_attach(proven_loop_t *loop, proven_loop_fs_watch_t *slot,
                                         proven_fs_watch_t *watch,
                                         const proven_loop_fs_watch_fns_t *fns, void *ctx) {
    if (!loop || !slot || !watch || !fns || !fns->ready || !fns->closed) return PROVEN_ERR_INVALID_ARG;
    if (!proven_fs_watch_loop_claim_(watch)) return PROVEN_ERR_BUSY;

    loop_fs_watch_slot_t *s = (loop_fs_watch_slot_t *)(void *)slot;
    *s = (loop_fs_watch_slot_t){
        .watch = watch,
        .fns = fns,
        .user_ctx = ctx,
    };

#if defined(_WIN32) || defined(_WIN64)
    proven_err_t te = proven_fs_watch_win_take_initial_(watch);
    if (te != PROVEN_OK) {
        s->watch = (void *)0;
        proven_fs_watch_loop_release_(watch);
        return te;
    }
    proven_uintptr_t h = proven_fs_watch_win_handle_(watch);
    proven_err_t e = proven_loop_watch_attach_iocp_(loop, &s->base, h, &g_lfw_ops, s);
#else
    int fd = proven_fs_watch_fd_(watch);
    if (fd < 0) {
        s->watch = (void *)0;
        proven_fs_watch_loop_release_(watch);
        return PROVEN_ERR_UNSUPPORTED;
    }
    proven_err_t e = proven_loop_watch_attach_fd_(loop, &s->base, fd, &g_lfw_ops, s);
#endif
    if (e != PROVEN_OK) {
        s->watch = (void *)0;
        proven_fs_watch_loop_release_(watch);
    }
    return e;
}

void proven_loop_fs_watch_close(proven_loop_t *loop, proven_loop_fs_watch_t *slot) {
    if (!loop || !slot) return;
    loop_fs_watch_slot_t *s = (loop_fs_watch_slot_t *)(void *)slot;
    if (!s->watch) return;
    proven_loop_watch_close_(loop, &s->base);
}

#endif /* !PROVEN_FREESTANDING && !PROVEN_NO_NET && has fs_watch.h */
